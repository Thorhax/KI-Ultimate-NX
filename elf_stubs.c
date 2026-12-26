// elf_stubs.c: libelf, as far as the Switch Mesa 26 SDK asks for it (NVK loading CUDA "cubin" modules, which neither GL
// nor Zink does here): every call says libelf is not there, so a cubin load fails cleanly instead of linking libelf
#include <stddef.h>
typedef struct Elf Elf; typedef struct Elf_Scn Elf_Scn; typedef struct Elf_Data Elf_Data;
unsigned elf_version(unsigned v) { (void)v; return 0; }   // EV_NONE: "this libelf cannot be used"
int elf_errno(void) { return -1; }
const char *elf_errmsg(int e) { (void)e; return "libelf is not part of this build"; }
Elf *elf_memory(char *image, size_t size) { (void)image; (void)size; return NULL; }
int elf_end(Elf *e) { (void)e; return 0; }
int elf_kind(Elf *e) { (void)e; return 0; }   // ELF_K_NONE
void *elf64_getehdr(Elf *e) { (void)e; return NULL; }
void *elf64_getshdr(Elf_Scn *s) { (void)s; return NULL; }
int elf_getshdrstrndx(Elf *e, size_t *n) { (void)e; if (n) *n = 0; return -1; }
Elf_Scn *elf_getscn(Elf *e, size_t i) { (void)e; (void)i; return NULL; }
Elf_Scn *elf_nextscn(Elf *e, Elf_Scn *s) { (void)e; (void)s; return NULL; }
Elf_Data *elf_getdata(Elf_Scn *s, Elf_Data *d) { (void)s; (void)d; return NULL; }
char *elf_strptr(Elf *e, size_t i, size_t o) { (void)e; (void)i; (void)o; return NULL; }
