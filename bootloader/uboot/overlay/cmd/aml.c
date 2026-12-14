// SPDX-License-Identifier: GPL-2.0+
/*
 * cmd/aml.c - load external ACPI tables (as pre-built .aml files) and
 * expose them to UEFI payloads as an ACPI 2.0 RSDP via the EFI config
 * table.
 *
 * TB710FU WoA P1: iterate on ACPI by replacing files on the rootfs,
 * never reflashing boot_a.
 *
 * Typical usage (WinPE boot):
 *   aml load scsi 0:14 /EFI/WOA/ACPI
 *   aml install
 *   aml status
 *   setenv efi_no_fdt 1
 *   efidebug boot add -b 0001 "WoA WinPE" scsi 0:14 /EFI/WOA/bootmgfw.efi
 *   bootefi bootmgr
 */

#define LOG_CATEGORY LOGC_EFI

#include <command.h>
#include <efi.h>
#include <efi_api.h>
#include <efi_loader.h>
#include <acpi/acpi_table.h>
#include <fs.h>
#include <mapmem.h>
#include <stdio.h>
#include <string.h>

/* ACPI 2.0 table GUID (this is what U-Boot's EFI_ACPI_TABLE_GUID is) */
static const efi_guid_t acpi20_guid = EFI_ACPI_TABLE_GUID;
/* Legacy ACPI 1.0 GUID, install the same RSDP under both */
static const efi_guid_t acpi10_guid =
	EFI_GUID(0xeb9d2d30, 0x2d88, 0x11d3,
		 0x9a, 0x16, 0x00, 0x90, 0x27, 0x3f, 0xc1, 0x4d);

#define AML_MAX_FILES	8
#define AML_ROLE_ACPI10	255

struct aml_file {
	char sig[5];
	u64 addr;
	size_t size;
	bool loaded;
};

static struct aml_file aml_files[AML_MAX_FILES];
static int aml_file_count;
static u64 aml_rsdp_addr;
static u64 aml_xsdt_addr;

static u8 aml_csum(const void *buf, size_t len)
{
	const u8 *p = buf;
	u8 sum = 0;

	while (len--)
		sum += *p++;
	return sum;
}

static struct aml_file *aml_find(const char *sig)
{
	int i;

	for (i = 0; i < aml_file_count; i++)
		if (!strncmp(aml_files[i].sig, sig, 4))
			return &aml_files[i];
	return NULL;
}

static int do_aml_load(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	static const char *const std[] = { "FACP.aml", "APIC.aml", "GTDT.aml",
					   "DSDT.aml", "FACS.aml" };
	const char *ifname, *dev_part, *dir;
	char path[256];
	int i, r;

	if (argc != 5)
		return CMD_RET_USAGE;
	ifname = argv[2];
	dev_part = argv[3];
	dir = argv[4];

	aml_file_count = 0;
	for (i = 0; i < (int)ARRAY_SIZE(std); i++) {
		struct aml_file *f = &aml_files[aml_file_count];
		loff_t size, actread;
		void *buf;
		u64 addr;
		efi_status_t ret;

		snprintf(path, sizeof(path), "%s/%s", dir, std[i]);

		r = fs_set_blk_dev(ifname, dev_part, FS_TYPE_ANY);
		if (r) {
			printf("aml: cannot open %s %s\n", ifname, dev_part);
			return CMD_RET_FAILURE;
		}
		r = fs_size(path, &size);
		if (r) {
			printf("aml: %s not found\n", path);
			return CMD_RET_FAILURE;
		}

		ret = efi_allocate_pages(EFI_ALLOCATE_ANY_PAGES,
					 EFI_ACPI_RECLAIM_MEMORY,
					 efi_size_in_pages(size), &addr);
		if (ret != EFI_SUCCESS) {
			printf("aml: alloc failed for %s\n", path);
			return CMD_RET_FAILURE;
		}
		buf = map_sysmem(addr, size);

		r = fs_set_blk_dev(ifname, dev_part, FS_TYPE_ANY);
		if (r) {
			printf("aml: cannot reopen %s %s\n", ifname, dev_part);
			return CMD_RET_FAILURE;
		}
		r = fs_read(path, addr, 0, size, &actread);
		if (r || actread != size) {
			printf("aml: read failed for %s\n", path);
			return CMD_RET_FAILURE;
		}

		f->addr = addr;
		f->size = size;
		f->loaded = true;
		memcpy(f->sig, buf, 4);
		f->sig[4] = 0;
		aml_file_count++;

		printf("aml: %-8s @ %#llx size %llu csum %s\n",
		       f->sig, (unsigned long long)addr,
		       (unsigned long long)size,
		       aml_csum(buf, size) == 0 ? "ok" : "BAD");
	}
	return CMD_RET_SUCCESS;
}

static int do_aml_install(struct cmd_tbl *cmdtp, int flag, int argc,
			  char *const argv[])
{
	struct aml_file *facp, *dsdt, *facs;
	struct acpi_table_header *hdr;
	struct acpi_rsdp *rsdp;
	struct acpi_xsdt *xsdt;
	u64 addr;
	efi_status_t ret;
	u8 csum;
	int n, i;

	if (aml_file_count == 0) {
		puts("aml: nothing loaded, run 'aml load' first\n");
		return CMD_RET_FAILURE;
	}

	facp = aml_find("FACP");
	dsdt = aml_find("DSDT");
	facs = aml_find("FACS");
	if (!facp || !dsdt) {
		puts("aml: FACP/DSDT missing\n");
		return CMD_RET_FAILURE;
	}

	/* patch FACP pointers to the freshly loaded DSDT/FACS.
	 * TRUE field offsets -- verified 2026-11-28 against iasl 20251212
	 * (-T FACP template) and struct acpi_fadt, which AGREE:
	 * X_FIRMWARE_CTRL @132, X_DSDT @140. There is NO reserved gap at
	 * 132..139; the earlier "spec offsets 140/148" memcpy variant wrote
	 * the FACS address into X_DSDT and the DSDT address into the
	 * X_PM1a_EVT GAS, black-screening ntoskrnl after ExitBootServices.
	 * Hardware-reduced ACPI (flag 1<<20) must not reference a FACS at
	 * all (ACPI 6.5 4.8.1): keep X_FIRMWARE_CTRL/FIRMWARE_CTRL zero. */
	hdr = map_sysmem(facp->addr, facp->size);
	{
		u8 *fp = (u8 *)hdr;
		struct acpi_fadt *f = (struct acpi_fadt *)hdr;
		u32 flags;
		bool hw_reduced;
		u64 fv = facs ? facs->addr : 0;
		u64 dv = dsdt->addr;

		memcpy(&flags, fp + 112, 4);	/* FADT flags, 4B aligned */
		hw_reduced = (flags & (1U << 20)) != 0;

		if (!hw_reduced) {
			f->x_firmware_ctrl = fv;
			if (fv < 0x100000000ULL)
				f->firmware_ctrl = (u32)fv;
		}
		f->x_dsdt = dv;
		if (dv < 0x100000000ULL)
			f->dsdt = (u32)dv;
		hdr->checksum = 0;
		hdr->checksum = -aml_csum(hdr, hdr->length);
	}

	/* RSDP (36 bytes, rev 2) */
	ret = efi_allocate_pages(EFI_ALLOCATE_ANY_PAGES,
				 EFI_ACPI_RECLAIM_MEMORY, 1, &addr);
	if (ret != EFI_SUCCESS)
		return CMD_RET_FAILURE;
	aml_rsdp_addr = addr;
	rsdp = map_sysmem(addr, 36);
	memset(rsdp, 0, EFI_PAGE_SIZE);
	memcpy(rsdp->signature, "RSD PTR ", 8);
	memcpy(rsdp->oem_id, "TB710FU", 6);
	rsdp->revision = 2;
	rsdp->rsdt_address = 0;
	rsdp->length = sizeof(struct acpi_rsdp);
	rsdp->xsdt_address = 0;
	csum = aml_csum(rsdp, 20);
	rsdp->checksum = -csum;

	/* XSDT with all loaded tables except FACS (referenced by FACP) */
	n = 0;
	for (i = 0; i < aml_file_count; i++)
		if (strncmp(aml_files[i].sig, "FACS", 4))
			n++;
	ret = efi_allocate_pages(EFI_ALLOCATE_ANY_PAGES,
				 EFI_ACPI_RECLAIM_MEMORY, 1, &addr);
	if (ret != EFI_SUCCESS)
		return CMD_RET_FAILURE;
	aml_xsdt_addr = addr;
	xsdt = map_sysmem(addr, EFI_PAGE_SIZE);
	memset(xsdt, 0, EFI_PAGE_SIZE);
	memcpy(xsdt->header.signature, "XSDT", 4);
	xsdt->header.length = sizeof(struct acpi_table_header) + n * 8;
	xsdt->header.revision = 1;
	memcpy(xsdt->header.oem_id, "TB710FU", 6);
	memcpy(xsdt->header.oem_table_id, "TB710FUP1", 8);
	xsdt->header.oem_revision = 1;
	memcpy(xsdt->header.creator_id, "U-BOOT", 4);
	xsdt->header.creator_revision = 1;
	n = 0;
	for (i = 0; i < aml_file_count; i++) {
		if (!strncmp(aml_files[i].sig, "FACS", 4))
			continue;
		xsdt->entry[n++] = aml_files[i].addr;
	}
	xsdt->header.checksum = 0;
	xsdt->header.checksum = -aml_csum(xsdt, xsdt->header.length);
	rsdp->xsdt_address = aml_xsdt_addr;
	csum = aml_csum(rsdp, 20);
	rsdp->checksum = -csum;
	csum = aml_csum(rsdp, sizeof(struct acpi_rsdp));
	rsdp->ext_checksum = -csum;

	ret = efi_install_configuration_table(&acpi20_guid, rsdp);
	if (ret != EFI_SUCCESS) {
		puts("aml: install ACPI2.0 config table failed\n");
		return CMD_RET_FAILURE;
	}
	ret = efi_install_configuration_table(&acpi10_guid, rsdp);
	if (ret != EFI_SUCCESS) {
		puts("aml: install ACPI1.0 config table failed\n");
		return CMD_RET_FAILURE;
	}

	printf("aml: RSDP @ %#llx (ACPI 2.0), XSDT @ %#llx, %d tables\n",
	       (unsigned long long)aml_rsdp_addr,
	       (unsigned long long)aml_xsdt_addr, n);
	return CMD_RET_SUCCESS;
}

static int do_aml_status(struct cmd_tbl *cmdtp, int flag, int argc,
			 char *const argv[])
{
	int i;

	for (i = 0; i < aml_file_count; i++) {
		struct aml_file *f = &aml_files[i];
		struct acpi_table_header *h = map_sysmem(f->addr, f->size);
		u8 c = aml_csum(h, h->length);

		printf("  %-4s @ %#llx size %-6u hdr_len %-6u csum %s\n",
		       f->sig, (unsigned long long)f->addr, (unsigned)f->size,
		       h->length, c == 0 ? "ok" : "BAD");
	}
	if (aml_rsdp_addr)
		printf("  RSDP @ %#llx  XSDT @ %#llx  (installed)\n",
		       (unsigned long long)aml_rsdp_addr,
		       (unsigned long long)aml_xsdt_addr);
	else
		puts("  not installed\n");
	return CMD_RET_SUCCESS;
}

static int do_aml(struct cmd_tbl *cmdtp, int flag, int argc,
		  char *const argv[])
{
	efi_status_t ret;

	if (argc < 2)
		return CMD_RET_USAGE;

	/* make sure the EFI object list exists before touching memory */
	if (!strcmp(argv[1], "load") || !strcmp(argv[1], "install")) {
		ret = efi_init_obj_list();
		if (ret != EFI_SUCCESS) {
			printf("aml: efi_init_obj_list failed (%lx)\n",
			       (unsigned long)ret);
			return CMD_RET_FAILURE;
		}
	}

	if (!strcmp(argv[1], "load"))
		return do_aml_load(cmdtp, flag, argc, argv);
	if (!strcmp(argv[1], "install"))
		return do_aml_install(cmdtp, flag, argc, argv);
	if (!strcmp(argv[1], "status"))
		return do_aml_status(cmdtp, flag, argc, argv);
	return CMD_RET_USAGE;
}

U_BOOT_CMD(aml, 5, 0, do_aml,
	   "TB710FU external ACPI table loader",
	   "load <interface> <dev:part> <dir>  - load FACP/APIC/GTDT/DSDT/FACS .aml from <dir>\n"
	   "aml install                        - build RSDP/XSDT and install EFI ACPI config tables\n"
	   "aml status                         - show loaded tables and install state\n"
	   "NOTE: pair with 'setenv efi_no_fdt 1' so bootefi exposes ACPI only\n");
