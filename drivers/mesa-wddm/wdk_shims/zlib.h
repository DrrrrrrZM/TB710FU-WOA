#pragma once
#define Z_FINISH 4
typedef void *gzFile;
static inline gzFile gzopen(const char *p, const char *m) { (void)p;(void)m; return (gzFile)0; }
static inline int gzwrite(gzFile f, const void *b, unsigned l) { (void)f;(void)b;(void)l; return 0; }
static inline int gzflush(gzFile f, int fl) { (void)f;(void)fl; return 0; }
static inline const char *gzerror(gzFile f, int *e) { (void)f; if (e) *e = 0; return ""; }
static inline int gzclose(gzFile f) { (void)f; return 0; }
