/* tests/host/iocs.h -- PC の試験で lib/font.c を組むための代わり (font_load だけが使う)。
 * 本物の sdk/iocs.h は TRAPA を使うので PC では組めない。試験は font_load を呼ばない。 */
static inline int iocs_fs_stat(const char *path) { (void)path; return -1; }
static inline int iocs_fs_read(const char *path, int ofs, int size, void *dst)
{ (void)path; (void)ofs; (void)size; (void)dst; return -1; }
