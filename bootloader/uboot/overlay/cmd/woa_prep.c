// SPDX-License-Identifier: GPL-2.0+
/*
 * woa_prep - Prepare TB710FU GPT partition types and patch BCD GUIDs in-place
 * before chainloading Mu-Silicium UEFI -> Windows 11 ARM64.
 *
 * Idempotent: on subsequent boots, GPT types already match and BCD sentinel
 * GUIDs are already replaced, so zero writes occur.
 */

#include <blk.h>
#include <command.h>
#include <fs.h>
#include <malloc.h>
#include <mapmem.h>
#include <memalign.h>
#include <part.h>
#include <part_efi.h>
#include <stdio.h>
#include <string.h>
#include <u-boot/crc.h>

#define WOA_BCD_PATH "/EFI/Microsoft/Boot/BCD"
#define WOA_MAX_BCD_SIZE (256 * 1024)

/* Stock TB710FU proinfo type GUID: 1dfd76d9-7e4f-434b-9dc6-28f9c983cd91 */
static const efi_guid_t proinfo_type_guid =
	EFI_GUID(0x1dfd76d9, 0x7e4f, 0x434b,
		 0x9d, 0xc6, 0x28, 0xf9, 0xc9, 0x83, 0xcd, 0x91);

static const efi_guid_t esp_type_guid = PARTITION_SYSTEM_GUID;
static const efi_guid_t basic_data_guid = PARTITION_BASIC_DATA_GUID;

/*
 * 16-byte little-endian sentinel GUIDs embedded in the shipped BCD template:
 *   disk: 11111111-2222-3333-4444-555555555501
 *   esp : 11111111-2222-3333-4444-555555555502
 *   win : 11111111-2222-3333-4444-555555555503
 */
static const efi_guid_t sentinel_disk_guid =
	EFI_GUID(0x11111111, 0x2222, 0x3333,
		 0x44, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x01);
static const efi_guid_t sentinel_esp_guid =
	EFI_GUID(0x11111111, 0x2222, 0x3333,
		 0x44, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x02);
static const efi_guid_t sentinel_win_guid =
	EFI_GUID(0x11111111, 0x2222, 0x3333,
		 0x44, 0x44, 0x55, 0x55, 0x55, 0x55, 0x55, 0x03);

static bool part_name_eq(const efi_char16_t *name_u16, const char *ascii)
{
	size_t i;

	for (i = 0; i < PARTNAME_SZ; i++) {
		u16 c = le16_to_cpu(name_u16[i]);

		if (c != (u8)ascii[i])
			return false;
		if (ascii[i] == '\0')
			return true;
	}
	return ascii[PARTNAME_SZ] == '\0';
}

static bool part_name_ends_with(const efi_char16_t *name_u16,
				const char *suffix)
{
	size_t nlen = 0, slen = strlen(suffix);
	size_t i;

	while (nlen < PARTNAME_SZ && le16_to_cpu(name_u16[nlen]) != 0)
		nlen++;
	if (nlen < slen)
		return false;
	for (i = 0; i < slen; i++) {
		if (le16_to_cpu(name_u16[nlen - slen + i]) != (u8)suffix[i])
			return false;
	}
	return true;
}

static bool guid_eq(const efi_guid_t *a, const efi_guid_t *b)
{
	return memcmp(a->b, b->b, 16) == 0;
}

/*
 * Qualcomm ABL A/B metadata in GPT entry byte 54 (attributes byte 6):
 *   bits 0..3: priority (non-zero = active slot)
 *   bits 4..5: tries_remaining (0..3, decremented on every boot by ABL)
 *   bit  6   : successful_boot (0x40, cleared by ABL on every boot)
 *   bit  7   : unbootable (0x80)
 *
 * Windows never marks Qualcomm A/B slots successful, so after ~7 reboots
 * ABL exhausts tries_remaining and drops to bootloader. Refresh slot A
 * on every boot before chainloading Mu UEFI.
 */
#define AB_ATTR_BYTE_OFF 54
#define AB_ATTR_TRIES_MAX 0x30
#define AB_ATTR_SUCCESSFUL 0x40
#define AB_ATTR_UNBOOTABLE 0x80

static int mark_ab_slot_successful(struct blk_desc *desc)
{
	u32 blksz = desc->blksz;
	u8 *hdr_buf = NULL;
	u8 *bak_buf = NULL;
	u8 *pte_buf = NULL;
	gpt_header *hdr, *bak;
	gpt_entry *pte;
	u32 num_ent, ent_sz, hdr_sz, orig_crc, calc_crc;
	u32 pte_bytes, pte_blks;
	u64 ent_lba, alt_lba, bak_ent_lba;
	int boot_a_idx = -1, changed = 0;
	int ret = -ENOENT;
	u32 i;

	if (blksz < 512 || blksz > 4096)
		return -EINVAL;

	hdr_buf = malloc_cache_aligned(blksz);
	bak_buf = malloc_cache_aligned(blksz);
	if (!hdr_buf || !bak_buf) {
		ret = -ENOMEM;
		goto out;
	}

	if (blk_dread(desc, GPT_PRIMARY_PARTITION_TABLE_LBA, 1, hdr_buf) != 1)
		goto out;

	hdr = (gpt_header *)hdr_buf;
	if (le64_to_cpu(hdr->signature) != GPT_HEADER_SIGNATURE_UBOOT)
		goto out;

	hdr_sz = le32_to_cpu(hdr->header_size);
	num_ent = le32_to_cpu(hdr->num_partition_entries);
	ent_sz = le32_to_cpu(hdr->sizeof_partition_entry);
	ent_lba = le64_to_cpu(hdr->partition_entry_lba);
	alt_lba = le64_to_cpu(hdr->alternate_lba);

	if (hdr_sz < sizeof(gpt_header) || hdr_sz > blksz ||
	    ent_sz != sizeof(gpt_entry) || num_ent == 0 || num_ent > 128)
		goto out;

	orig_crc = le32_to_cpu(hdr->header_crc32);
	hdr->header_crc32 = 0;
	calc_crc = crc32(0, hdr_buf, hdr_sz);
	hdr->header_crc32 = cpu_to_le32(orig_crc);
	if (calc_crc != orig_crc)
		goto out;

	pte_bytes = num_ent * ent_sz;
	pte_blks = (pte_bytes + blksz - 1) / blksz;
	pte_buf = malloc_cache_aligned(pte_blks * blksz);
	if (!pte_buf) {
		ret = -ENOMEM;
		goto out;
	}

	if (blk_dread(desc, ent_lba, pte_blks, pte_buf) != pte_blks)
		goto out;

	calc_crc = crc32(0, pte_buf, pte_bytes);
	if (calc_crc != le32_to_cpu(hdr->partition_entry_array_crc32))
		goto out;

	pte = (gpt_entry *)pte_buf;
	for (i = 0; i < num_ent; i++) {
		if (part_name_eq(pte[i].partition_name, "boot_a")) {
			boot_a_idx = i;
			break;
		}
	}
	if (boot_a_idx < 0)
		goto out;

	for (i = 0; i < num_ent; i++) {
		u8 *raw = (u8 *)&pte[i];
		u8 ab, new_ab;

		if (!part_name_ends_with(pte[i].partition_name, "_a"))
			continue;
		ab = raw[AB_ATTR_BYTE_OFF];
		if ((ab & 0x0f) == 0)
			continue;
		new_ab = (ab | AB_ATTR_SUCCESSFUL | AB_ATTR_TRIES_MAX) &
			 ~AB_ATTR_UNBOOTABLE;
		if (new_ab != ab) {
			raw[AB_ATTR_BYTE_OFF] = new_ab;
			changed++;
		}
	}

	if (changed > 0) {
		u32 new_pte_crc = crc32(0, pte_buf, pte_bytes);

		hdr->partition_entry_array_crc32 = cpu_to_le32(new_pte_crc);
		hdr->header_crc32 = 0;
		hdr->header_crc32 = cpu_to_le32(crc32(0, hdr_buf, hdr_sz));

		if (blk_dwrite(desc, ent_lba, pte_blks, pte_buf) != pte_blks ||
		    blk_dwrite(desc, GPT_PRIMARY_PARTITION_TABLE_LBA, 1, hdr_buf) != 1) {
			printf("woa_prep: failed writing primary A/B GPT\n");
			ret = -EIO;
			goto out;
		}

		if (alt_lba > 1 && alt_lba < desc->lba &&
		    blk_dread(desc, alt_lba, 1, bak_buf) == 1) {
			bak = (gpt_header *)bak_buf;
			if (le64_to_cpu(bak->signature) == GPT_HEADER_SIGNATURE_UBOOT) {
				bak_ent_lba = le64_to_cpu(bak->partition_entry_lba);
				bak->partition_entry_array_crc32 = cpu_to_le32(new_pte_crc);
				bak->header_crc32 = 0;
				bak->header_crc32 = cpu_to_le32(crc32(0, bak_buf, hdr_sz));
				blk_dwrite(desc, bak_ent_lba, pte_blks, pte_buf);
				blk_dwrite(desc, alt_lba, 1, bak_buf);
			}
		}
		printf("woa_prep: marked %d slot-a partition(s) successful (tries=3)\n",
		       changed);
	}
	ret = 0;

out:
	free(pte_buf);
	free(bak_buf);
	free(hdr_buf);
	return ret;
}

static int replace_guid_in_buf(u8 *buf, size_t len,
			       const u8 old_g[16], const u8 new_g[16])
{
	size_t i;
	int count = 0;

	if (len < 16 || memcmp(old_g, new_g, 16) == 0)
		return 0;

	for (i = 0; i + 16 <= len; i++) {
		if (memcmp(buf + i, old_g, 16) == 0) {
			memcpy(buf + i, new_g, 16);
			count++;
			i += 15;
		}
	}
	return count;
}

static int patch_gpt_types(struct blk_desc *desc,
			   int *out_super_part,
			   u8 out_disk_guid[16],
			   u8 out_esp_guid[16],
			   u8 out_win_guid[16])
{
	u32 blksz = desc->blksz;
	u8 *hdr_buf = NULL;
	u8 *bak_buf = NULL;
	u8 *pte_buf = NULL;
	gpt_header *hdr, *bak;
	gpt_entry *pte;
	u32 num_ent, ent_sz, hdr_sz, orig_crc, calc_crc;
	u32 pte_bytes, pte_blks;
	u64 ent_lba, alt_lba, bak_ent_lba;
	int super_idx = -1, user_idx = -1, proinfo_idx = -1;
	bool dirty = false;
	int ret = -ENOENT;
	u32 i;

	if (blksz < 512 || blksz > 4096)
		return -EINVAL;

	hdr_buf = malloc_cache_aligned(blksz);
	bak_buf = malloc_cache_aligned(blksz);
	if (!hdr_buf || !bak_buf) {
		ret = -ENOMEM;
		goto out;
	}

	if (blk_dread(desc, GPT_PRIMARY_PARTITION_TABLE_LBA, 1, hdr_buf) != 1)
		goto out;

	hdr = (gpt_header *)hdr_buf;
	if (le64_to_cpu(hdr->signature) != GPT_HEADER_SIGNATURE_UBOOT)
		goto out;

	hdr_sz = le32_to_cpu(hdr->header_size);
	num_ent = le32_to_cpu(hdr->num_partition_entries);
	ent_sz = le32_to_cpu(hdr->sizeof_partition_entry);
	ent_lba = le64_to_cpu(hdr->partition_entry_lba);
	alt_lba = le64_to_cpu(hdr->alternate_lba);

	if (hdr_sz < sizeof(gpt_header) || hdr_sz > blksz ||
	    ent_sz != sizeof(gpt_entry) || num_ent == 0 || num_ent > 128)
		goto out;

	orig_crc = le32_to_cpu(hdr->header_crc32);
	hdr->header_crc32 = 0;
	calc_crc = crc32(0, hdr_buf, hdr_sz);
	hdr->header_crc32 = cpu_to_le32(orig_crc);
	if (calc_crc != orig_crc)
		goto out;

	pte_bytes = num_ent * ent_sz;
	pte_blks = (pte_bytes + blksz - 1) / blksz;
	pte_buf = malloc_cache_aligned(pte_blks * blksz);
	if (!pte_buf) {
		ret = -ENOMEM;
		goto out;
	}

	if (blk_dread(desc, ent_lba, pte_blks, pte_buf) != pte_blks)
		goto out;

	calc_crc = crc32(0, pte_buf, pte_bytes);
	if (calc_crc != le32_to_cpu(hdr->partition_entry_array_crc32))
		goto out;

	pte = (gpt_entry *)pte_buf;
	for (i = 0; i < num_ent; i++) {
		if (part_name_eq(pte[i].partition_name, "super"))
			super_idx = i;
		else if (part_name_eq(pte[i].partition_name, "userdata"))
			user_idx = i;
		else if (part_name_eq(pte[i].partition_name, "proinfo"))
			proinfo_idx = i;
	}

	if (super_idx < 0 || user_idx < 0)
		goto out;

	/* Heal proinfo if an earlier installer mistyped it as ESP */
	if (proinfo_idx >= 0 &&
	    guid_eq(&pte[proinfo_idx].partition_type_guid, &esp_type_guid)) {
		pte[proinfo_idx].partition_type_guid = proinfo_type_guid;
		dirty = true;
		printf("woa_prep: restored proinfo (part %d) type GUID\n",
		       proinfo_idx + 1);
	}

	if (!guid_eq(&pte[super_idx].partition_type_guid, &esp_type_guid)) {
		pte[super_idx].partition_type_guid = esp_type_guid;
		dirty = true;
		printf("woa_prep: set super (part %d) type -> ESP\n",
		       super_idx + 1);
	}

	if (!guid_eq(&pte[user_idx].partition_type_guid, &basic_data_guid)) {
		pte[user_idx].partition_type_guid = basic_data_guid;
		dirty = true;
		printf("woa_prep: set userdata (part %d) type -> Basic Data\n",
		       user_idx + 1);
	}

	if (dirty) {
		u32 new_pte_crc = crc32(0, pte_buf, pte_bytes);

		hdr->partition_entry_array_crc32 = cpu_to_le32(new_pte_crc);
		hdr->header_crc32 = 0;
		hdr->header_crc32 = cpu_to_le32(crc32(0, hdr_buf, hdr_sz));

		if (blk_dwrite(desc, ent_lba, pte_blks, pte_buf) != pte_blks ||
		    blk_dwrite(desc, GPT_PRIMARY_PARTITION_TABLE_LBA, 1, hdr_buf) != 1) {
			printf("woa_prep: failed writing primary GPT\n");
			ret = -EIO;
			goto out;
		}

		/* Keep backup GPT in sync if valid */
		if (alt_lba > 1 && alt_lba < desc->lba &&
		    blk_dread(desc, alt_lba, 1, bak_buf) == 1) {
			bak = (gpt_header *)bak_buf;
			if (le64_to_cpu(bak->signature) == GPT_HEADER_SIGNATURE_UBOOT) {
				bak_ent_lba = le64_to_cpu(bak->partition_entry_lba);
				bak->partition_entry_array_crc32 = cpu_to_le32(new_pte_crc);
				bak->header_crc32 = 0;
				bak->header_crc32 = cpu_to_le32(crc32(0, bak_buf, hdr_sz));
				blk_dwrite(desc, bak_ent_lba, pte_blks, pte_buf);
				blk_dwrite(desc, alt_lba, 1, bak_buf);
			}
		}
	}

	*out_super_part = super_idx + 1;
	memcpy(out_disk_guid, hdr->disk_guid.b, 16);
	memcpy(out_esp_guid, pte[super_idx].unique_partition_guid.b, 16);
	memcpy(out_win_guid, pte[user_idx].unique_partition_guid.b, 16);
	ret = 0;

out:
	free(pte_buf);
	free(bak_buf);
	free(hdr_buf);
	return ret;
}

static int patch_bcd_file(int devnum, int super_part,
			  const u8 disk_guid[16],
			  const u8 esp_guid[16],
			  const u8 win_guid[16])
{
	char dev_part[16];
	loff_t fsize = 0, actread = 0, actwrite = 0;
	u8 *buf = NULL;
	int n_disk, n_esp, n_win;
	int ret;

	snprintf(dev_part, sizeof(dev_part), "%d:%x", devnum, super_part);

	ret = fs_set_blk_dev("scsi", dev_part, FS_TYPE_FAT);
	if (ret) {
		printf("woa_prep: FAT mount scsi %s failed (%d)\n", dev_part, ret);
		return ret;
	}

	ret = fs_size(WOA_BCD_PATH, &fsize);
	if (ret || fsize < 4096 || fsize > WOA_MAX_BCD_SIZE) {
		printf("woa_prep: %s missing or invalid size (%lld)\n",
		       WOA_BCD_PATH, fsize);
		return ret ? ret : -EINVAL;
	}

	buf = malloc_cache_aligned(fsize);
	if (!buf)
		return -ENOMEM;

	ret = fs_set_blk_dev("scsi", dev_part, FS_TYPE_FAT);
	if (!ret)
		ret = fs_read(WOA_BCD_PATH, map_to_sysmem(buf), 0, fsize, &actread);
	if (ret || actread != fsize) {
		printf("woa_prep: read %s failed (%d)\n", WOA_BCD_PATH, ret);
		free(buf);
		return ret ? ret : -EIO;
	}

	if (memcmp(buf, "regf", 4) != 0) {
		printf("woa_prep: %s is not a registry hive\n", WOA_BCD_PATH);
		free(buf);
		return -EINVAL;
	}

	/* Only patch inside hbin area (>= 0x1000); regf header checksum stays valid */
	n_disk = replace_guid_in_buf(buf + 0x1000, fsize - 0x1000,
				     sentinel_disk_guid.b, disk_guid);
	n_esp = replace_guid_in_buf(buf + 0x1000, fsize - 0x1000,
				    sentinel_esp_guid.b, esp_guid);
	n_win = replace_guid_in_buf(buf + 0x1000, fsize - 0x1000,
				    sentinel_win_guid.b, win_guid);

	if (n_disk + n_esp + n_win > 0) {
		ret = fs_set_blk_dev("scsi", dev_part, FS_TYPE_FAT);
		if (!ret)
			ret = fs_write(WOA_BCD_PATH, map_to_sysmem(buf),
				       0, fsize, &actwrite);
		if (ret || actwrite != fsize) {
			printf("woa_prep: write %s failed (%d)\n", WOA_BCD_PATH, ret);
			free(buf);
			return ret ? ret : -EIO;
		}
		printf("woa_prep: patched BCD GUIDs (disk=%d esp=%d win=%d)\n",
		       n_disk, n_esp, n_win);
	}

	free(buf);
	return 0;
}

static int do_woa_prep(struct cmd_tbl *cmdtp, int flag, int argc,
		       char *const argv[])
{
	int devnum;
	bool found_woa = false;

	for (devnum = 0; devnum < 8; devnum++) {
		struct blk_desc *desc;
		int super_part = 0;
		u8 disk_guid[16], esp_guid[16], win_guid[16];

		desc = blk_get_devnum_by_uclass_id(UCLASS_SCSI, devnum);
		if (!desc || desc->type == DEV_TYPE_UNKNOWN)
			continue;

		mark_ab_slot_successful(desc);

		if (!found_woa &&
		    patch_gpt_types(desc, &super_part,
				    disk_guid, esp_guid, win_guid) == 0) {
			patch_bcd_file(devnum, super_part,
				       disk_guid, esp_guid, win_guid);
			found_woa = true;
		}
	}

	if (!found_woa) {
		printf("woa_prep: super/userdata GPT partitions not found\n");
		return CMD_RET_FAILURE;
	}
	return CMD_RET_SUCCESS;
}

U_BOOT_CMD(woa_prep, 1, 0, do_woa_prep,
	   "Fix TB710FU GPT types (super=ESP, userdata=Basic) and patch BCD GUIDs",
	   "");
