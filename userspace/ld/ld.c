// KOS's dynamic linker, /.kos/lib/ld.so: the PT_INTERP of every
// dynamically linked program.
//
// The kernel loads the program where it always does (unrelocated), loads
// this linker below it (at INTERP_BASE, with its own RELATIVE relocations
// done) and starts here (start.s). The linker then
//
//   1. finds the program's dynamic section from the program headers the
//      kernel says it loaded (proc DL_INFO, like Linux's auxv);
//   2. loads every library it needs (DT_NEEDED), and theirs, breadth first:
//      each is read into one anonymous mmap and its segments copied into
//      place; libraries are looked for in LD_LIBRARY_PATH, the needing
//      object's DT_RUNPATH ($ORIGIN is its folder), then /.kos/lib and /lib;
//   3. lays out static TLS: the program's own TLS stays where its local-exec
//      code expects it, every library's follows, then 8 KiB of room for
//      libraries dlopen loads later; the first thread gets a new TLS block
//      and the kernel is told the whole image (proc TLS_SET) for the
//      threads pthread_create makes;
//   4. relocates every object, last loaded first, binding every symbol at
//      once (no lazy binding): a symbol is looked up in the program, then
//      each library in load order (the global scope), then, for a library
//      dlopen'd without RTLD_GLOBAL, its own dependencies;
//   5. points the C library's __kos_dl at its dlopen API, runs each
//      library's initialisers (a library's dependencies' first, the
//      program's last), and returns the program's entry point.
//
// Libraries are ELF shared objects (ET_DYN) named lib<name>.dylib. The
// linker is a static PIE of its own, with nothing from the C library but
// its string functions, since it's what loads the C library. Everything it
// allocates comes from mmap.

#include <stddef.h>
#include <stdint.h>
#include "string.h"
#include "syscall.h"
#include "sys/kos_dl.h"

// ---- ELF ----------------------------------------------------------------------------

typedef struct {
    unsigned char e_ident[16];
    uint16_t e_type, e_machine;
    uint32_t e_version;
    uint64_t e_entry, e_phoff, e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize, e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx;
} Ehdr;

typedef struct {
    uint32_t p_type, p_flags;
    uint64_t p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_align;
} Phdr;

typedef struct {
    int64_t d_tag;
    uint64_t d_val;
} Dyn;

typedef struct {
    uint32_t st_name;
    unsigned char st_info, st_other;
    uint16_t st_shndx;
    uint64_t st_value, st_size;
} Sym;

typedef struct {
    uint64_t r_offset, r_info;
    int64_t r_addend;
} Rela;

enum { PT_LOAD = 1, PT_DYNAMIC = 2, PT_INTERP = 3, PT_TLS = 7 };
enum { ET_DYN = 3, EM_AARCH64 = 183 };
enum {
    DT_NULL = 0, DT_NEEDED = 1, DT_PLTRELSZ = 2, DT_HASH = 4, DT_STRTAB = 5, DT_SYMTAB = 6,
    DT_RELA = 7, DT_RELASZ = 8, DT_INIT = 12, DT_FINI = 13, DT_SONAME = 14, DT_RPATH = 15,
    DT_JMPREL = 23, DT_INIT_ARRAY = 25, DT_FINI_ARRAY = 26, DT_INIT_ARRAYSZ = 27,
    DT_FINI_ARRAYSZ = 28, DT_RUNPATH = 29, DT_FLAGS = 30, DT_RELRSZ = 35, DT_RELR = 36,
    DT_GNU_HASH = 0x6ffffef5, DT_FLAGS_1 = 0x6ffffffb,
};
enum { STB_LOCAL = 0, STB_GLOBAL = 1, STB_WEAK = 2, STB_GNU_UNIQUE = 10 };
enum { STT_NOTYPE = 0, STT_OBJECT = 1, STT_FUNC = 2, STT_SECTION = 3, STT_FILE = 4, STT_TLS = 6, STT_GNU_IFUNC = 10 };
enum { SHN_UNDEF = 0 };
enum {
    R_AARCH64_NONE = 0, R_AARCH64_ABS64 = 257, R_AARCH64_COPY = 1024, R_AARCH64_GLOB_DAT = 1025,
    R_AARCH64_JUMP_SLOT = 1026, R_AARCH64_RELATIVE = 1027, R_AARCH64_TLS_DTPMOD64 = 1028,
    R_AARCH64_TLS_DTPREL64 = 1029, R_AARCH64_TLS_TPREL64 = 1030, R_AARCH64_TLSDESC = 1031,
    R_AARCH64_IRELATIVE = 1032,
};

#define ST_BIND(i) ((i) >> 4)
#define ST_TYPE(i) ((i) & 15)
#define ST_VISIBILITY(o) ((o) & 3)
#define STV_HIDDEN 2

// ---- the kernel -----------------------------------------------------------------------

#define KFAIL ((uint64_t)-1)
#define PAGE 4096UL

static uint64_t svc(uint64_t nr, uint64_t sub, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3) {
    return kos_syscall(a0, a1, a2, a3, 0, sub, nr);
}

// To stderr.
static void print(const char* s) {
    svc(0x11, 2, 2, (uint64_t)s, strlen(s), 0);
}

__attribute__((noreturn)) static void die(const char* a, const char* b, const char* c) {
    print("ld.so: ");
    print(a);
    if (b) print(b);
    if (c) print(c);
    print("\n");
    svc(0x0, 0, 127, 0, 0, 0);
    for (;;) {}
}

// The kernel's last error text.
static const char* kernel_error(void) {
    static char why[200];
    long n = (long)svc(0xd, 5, (uint64_t)why, sizeof why - 1, 0, 0);
    why[n < 0 ? 0 : n > (long)sizeof why - 1 ? (long)sizeof why - 1 : n] = 0;
    return why;
}

static void* map(size_t len, int prot) {
    uint64_t at = svc(4, 8, 0, len, prot, 0);
    return at == KFAIL ? NULL : (void*)at;
}

static void unmap(void* at, size_t len) {
    if (at) svc(4, 9, (uint64_t)at, len, 0, 0);
}

static size_t round_up(size_t n, size_t to) {
    return (n + to - 1) / to * to;
}

// ---- memory -----------------------------------------------------------------------------

// A bump allocator over mmap'd chunks: the linker only ever frees whole
// objects, which own their own mappings.
static char* heap;
static size_t heap_left;

static void* alloc(size_t n) {
    n = round_up(n ? n : 1, 16);
    if (n > heap_left) {
        size_t chunk = round_up(n > 64 * 1024 ? n : 64 * 1024, PAGE);
        heap = map(chunk, 3);
        if (!heap) return NULL;
        heap_left = chunk;
    }
    void* p = heap;
    heap += n;
    heap_left -= n;
    memset(p, 0, n);
    return p;
}

static char* dup_str(const char* s) {
    size_t n = strlen(s) + 1;
    char* d = alloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

// ---- loaded objects ------------------------------------------------------------------

struct dso {
    struct dso* next;       // every loaded object, in load order
    struct dso* prev;
    char* name;             // as it was asked for (DT_NEEDED or dlopen's path)
    char* path;             // where it was found ("" for the program)
    uintptr_t base;         // what its addresses are relative to
    void* map;              // its mmap, and length (NULL for the program)
    size_t map_len;
    uintptr_t lo, hi;       // the addresses its segments cover
    Phdr* phdr;
    int phnum;
    Dyn* dynv;
    const char* strtab;
    Sym* syms;
    uint32_t* hash;         // DT_HASH
    uint32_t* gnu_hash;     // DT_GNU_HASH
    size_t nsyms;
    struct dso** deps;      // what it needs (DT_NEEDED), in order
    int ndeps;
    int refs;               // dlopen's and dependents' references
    int global;             // in the global scope
    int relocated, inited, finied;
    int is_main;
    int dlopened;           // loaded by dlopen (not at start)
    int mark;               // for walks
    // Static TLS: where its block is from the thread pointer, and its image.
    size_t tls_offset, tls_memsz, tls_filesz, tls_align;
    void* tls_image;
    size_t tls_id;
    // What dlinfo(RTLD_DI_LINKMAP) hands out (libc's struct link_map).
    struct {
        uintptr_t l_addr;
        char* l_name;
        void* l_ld;
        void* l_next;
        void* l_prev;
    } lm;
};

static struct dso* head;
static struct dso* tail;
static struct dso ld_self;  // this linker, for dladdr only
static int started;         // the program is running: libraries come from dlopen now
static size_t tls_end = 16; // the end of static TLS, from the thread pointer
static size_t tls_align = 16;
static size_t next_tls_id = 1;

static char error_buf[256];
static int have_error;

static void set_error5(const char* a, const char* b, const char* c, const char* d, const char* e) {
    const char* parts[5] = {a, b, c, d, e};
    size_t n = 0;
    for (int i = 0; i < 5; i++) {
        for (const char* p = parts[i]; p && *p && n < sizeof error_buf - 1; p++) error_buf[n++] = *p;
    }
    error_buf[n] = 0;
    have_error = 1;
}

static void set_error(const char* a, const char* b, const char* c) {
    set_error5(a, b, c, NULL, NULL);
}

// The one lock around everything here: libraries load one at a time.
static volatile int lock_word;
static void lock(void) {
    while (__atomic_exchange_n(&lock_word, 1, __ATOMIC_ACQUIRE)) svc(0x9, 0, 0, 0, 0, 0);  // yield
}
static void unlock(void) {
    __atomic_store_n(&lock_word, 0, __ATOMIC_RELEASE);
}

static uint64_t dyn_get(struct dso* d, int64_t tag) {
    for (Dyn* v = d->dynv; v && v->d_tag != DT_NULL; v++)
        if (v->d_tag == tag) return v->d_val;
    return 0;
}

// Reads what its dynamic section says: symbol and string tables, hashes.
static void decode_dynamic(struct dso* d) {
    if (!d->dynv) return;
    d->strtab = (const char*)(d->base + dyn_get(d, DT_STRTAB));
    d->syms = (Sym*)(d->base + dyn_get(d, DT_SYMTAB));
    uint64_t h = dyn_get(d, DT_HASH);
    uint64_t g = dyn_get(d, DT_GNU_HASH);
    d->hash = h ? (uint32_t*)(d->base + h) : NULL;
    d->gnu_hash = g ? (uint32_t*)(d->base + g) : NULL;
    if (d->hash) {
        d->nsyms = d->hash[1];
    } else if (d->gnu_hash) {
        // The highest symbol a bucket starts at, then follow its chain.
        uint32_t nbuckets = d->gnu_hash[0], symoffset = d->gnu_hash[1], bloom = d->gnu_hash[2];
        uint32_t* buckets = d->gnu_hash + 4 + bloom * 2;
        uint32_t* chain = buckets + nbuckets;
        uint32_t last = 0;
        for (uint32_t i = 0; i < nbuckets; i++)
            if (buckets[i] > last) last = buckets[i];
        if (last >= symoffset) {
            while (!(chain[last - symoffset] & 1)) last++;
            d->nsyms = last + 1;
        } else {
            d->nsyms = symoffset;
        }
    }
}

static uint32_t sysv_hash(const char* s) {
    uint32_t h = 0;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
        h = (h << 4) + *p;
        uint32_t g = h & 0xf0000000;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static uint32_t gnu_hash(const char* s) {
    uint32_t h = 5381;
    for (const unsigned char* p = (const unsigned char*)s; *p; p++) h = h * 33 + *p;
    return h;
}

// A symbol definition that other objects may bind to.
static int exported(const Sym* s) {
    int bind = ST_BIND(s->st_info), type = ST_TYPE(s->st_info);
    if (s->st_shndx == SHN_UNDEF) return 0;
    if (bind != STB_GLOBAL && bind != STB_WEAK && bind != STB_GNU_UNIQUE) return 0;
    if (ST_VISIBILITY(s->st_other) == STV_HIDDEN) return 0;
    if (s->st_value == 0 && type != STT_TLS) return 0;
    return type == STT_NOTYPE || type == STT_OBJECT || type == STT_FUNC || type == STT_TLS || type == STT_GNU_IFUNC;
}

// The definition of `name` in one object, or NULL.
static Sym* find_in(struct dso* d, const char* name, uint32_t gh, uint32_t sh) {
    if (!d->syms) return NULL;
    if (d->gnu_hash) {
        uint32_t* g = d->gnu_hash;
        uint32_t nbuckets = g[0], symoffset = g[1], bloom_size = g[2], shift = g[3];
        uint64_t* bloom = (uint64_t*)(g + 4);
        uint32_t* buckets = (uint32_t*)(bloom + bloom_size);
        uint32_t* chain = buckets + nbuckets;
        uint64_t word = bloom[(gh / 64) % bloom_size];
        if (!((word >> (gh % 64)) & (word >> ((gh >> shift) % 64)) & 1)) return NULL;
        uint32_t i = buckets[gh % nbuckets];
        if (i < symoffset) return NULL;
        for (;; i++) {
            uint32_t h = chain[i - symoffset];
            if ((h | 1) == (gh | 1)) {
                Sym* s = d->syms + i;
                if (!strcmp(d->strtab + s->st_name, name) && exported(s)) return s;
            }
            if (h & 1) return NULL;
        }
    }
    if (d->hash) {
        uint32_t nbucket = d->hash[0];
        uint32_t* bucket = d->hash + 2;
        uint32_t* chain = bucket + nbucket;
        for (uint32_t i = bucket[sh % nbucket]; i; i = chain[i]) {
            Sym* s = d->syms + i;
            if (!strcmp(d->strtab + s->st_name, name) && exported(s)) return s;
        }
        return NULL;
    }
    for (size_t i = 1; i < d->nsyms; i++) {
        Sym* s = d->syms + i;
        if (!strcmp(d->strtab + s->st_name, name) && exported(s)) return s;
    }
    return NULL;
}

struct found {
    struct dso* dso;
    Sym* sym;
};

// Marks root and everything it needs, recursively.
static void mark_tree(struct dso* root) {
    if (root->mark) return;
    root->mark = 1;
    for (int i = 0; i < root->ndeps; i++) mark_tree(root->deps[i]);
}

// Looks `name` up in d and everything it needs, breadth first.
static struct found find_in_tree(struct dso* root, const char* name, uint32_t gh, uint32_t sh) {
    struct found weak = {0};
    struct dso* queue[256];
    int n = 0, at = 0;
    for (struct dso* d = head; d; d = d->next) d->mark = 0;
    queue[n++] = root;
    root->mark = 1;
    while (at < n) {
        struct dso* d = queue[at++];
        Sym* s = find_in(d, name, gh, sh);
        if (s) {
            if (ST_BIND(s->st_info) != STB_WEAK) return (struct found){d, s};
            if (!weak.sym) weak = (struct found){d, s};
        }
        for (int i = 0; i < d->ndeps && n < 256; i++)
            if (!d->deps[i]->mark) {
                d->deps[i]->mark = 1;
                queue[n++] = d->deps[i];
            }
    }
    return weak;
}

// Looks `name` up for object `from`: the global scope in load order
// (skipping the program, for a COPY relocation, which is the program's
// own), then from's own tree. A strong definition wins over a weak one
// found first.
static struct found lookup(const char* name, struct dso* from, int skip_main) {
    uint32_t gh = gnu_hash(name), sh = sysv_hash(name);
    struct found weak = {0};
    for (struct dso* d = head; d; d = d->next) {
        if (!d->global || (skip_main && d->is_main)) continue;
        Sym* s = find_in(d, name, gh, sh);
        if (!s) continue;
        if (ST_BIND(s->st_info) != STB_WEAK) return (struct found){d, s};
        if (!weak.sym) weak = (struct found){d, s};
    }
    if (weak.sym) return weak;
    if (from && !from->global) return find_in_tree(from, name, gh, sh);
    return weak;
}

// ---- loading ------------------------------------------------------------------------------

static int contains(const char* s, char c) {
    for (; *s; s++)
        if (*s == c) return 1;
    return 0;
}

// A library file, open: its descriptor, size, and its first bytes (the
// headers), read into `head`.
#define HEAD_MAX 4096
struct lfile {
    long fd;
    size_t size;
    size_t head_len;
    char head[HEAD_MAX];
};

static void close_file(struct lfile* f) {
    if (f->fd >= 0) svc(0x11, 3, f->fd, 0, 0, 0);
    f->fd = -1;
}

// Reads `len` bytes at `offset` of the file into `to`. 0 on success.
static int read_at(struct lfile* f, uint64_t offset, void* to, size_t len) {
    if ((long)svc(0x11, 4, f->fd, offset, 0, 0) != (long)offset) return -1;
    size_t got = 0;
    while (got < len) {
        long n = (long)svc(0x11, 1, f->fd, (uint64_t)to + got, len - got, 0);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

// Opens `path` and reads its headers. 0, or -1 if it can't be read.
static int open_file(const char* path, struct lfile* f) {
    f->fd = (long)svc(0x11, 0, (uint64_t)path, strlen(path), 0, 0);
    if (f->fd < 0) return -1;
    long size = (long)svc(0x11, 4, f->fd, 0, 2, 0);
    f->size = size > 0 ? (size_t)size : 0;
    f->head_len = f->size < HEAD_MAX ? f->size : HEAD_MAX;
    if (size <= 0 || read_at(f, 0, f->head, f->head_len) < 0) {
        close_file(f);
        return -1;
    }
    return 0;
}

static const char* env_lookup(const char* name) {
    static char* block;
    static long len;
    if (!block) {
        len = (long)svc(0xa, 2, 0, 0, 0, 0);
        if (len <= 0) return NULL;
        block = alloc((size_t)len + 1);
        if (!block) return NULL;
        svc(0xa, 2, (uint64_t)block, (uint64_t)len, 0, 0);
    }
    size_t n = strlen(name);
    for (char* p = block; p < block + len; p += strlen(p) + 1)
        if (!strncmp(p, name, n) && p[n] == '=') return p + n + 1;
    return NULL;
}

static struct dso* find_loaded(const char* name) {
    for (struct dso* d = head; d; d = d->next) {
        if (d->is_main) continue;
        if (!strcmp(d->name, name) || !strcmp(d->path, name)) return d;
        uint64_t soname = d->dynv ? dyn_get(d, DT_SONAME) : 0;
        if (soname && !strcmp(d->strtab + soname, name)) return d;
    }
    return NULL;
}

// Tries dir/name. A buffer for the path is returned with the file.
static int try_dir(const char* dir, size_t dir_len, const char* name, char* path, struct lfile* f) {
    size_t n = strlen(name);
    if (dir_len + 1 + n + 1 > 512) return -1;
    memcpy(path, dir, dir_len);
    size_t at = dir_len;
    if (at && path[at - 1] != '/') path[at++] = '/';
    memcpy(path + at, name, n + 1);
    return open_file(path, f);
}

// Searches a ':'-separated list of folders, with $ORIGIN as `origin`.
static int search_list(const char* list, const char* origin, const char* name, char* path, struct lfile* f) {
    while (list && *list) {
        const char* end = list;
        while (*end && *end != ':') end++;
        char dir[256];
        size_t dn = 0;
        for (const char* p = list; p < end && dn < sizeof dir - 1;) {
            if (origin && !strncmp(p, "$ORIGIN", 7)) {
                for (const char* o = origin; *o && dn < sizeof dir - 1; o++) dir[dn++] = *o;
                p += 7;
            } else {
                dir[dn++] = *p++;
            }
        }
        dir[dn] = 0;
        if (dn && try_dir(dir, dn, name, path, f) == 0) return 0;
        list = *end ? end + 1 : end;
    }
    return -1;
}

static void unload_mapping(struct dso* d) {
    unmap(d->map, d->map_len);
    d->map = NULL;
}

// Puts one PT_LOAD segment in place. Its pages come from the kernel's
// file cache (mem MAP_FILE), shared with every program using the same
// library until one writes to a page; if that can't be done (a segment
// not aligned like its file offset, or sharing a page with the last one),
// it's read in. The part past the file's bytes (.bss) is zeroed.
static int load_segment(struct dso* d, struct lfile* f, Phdr* p, uintptr_t* mapped_to) {
    uintptr_t va = d->base + p->p_vaddr;
    if (p->p_filesz) {
        uintptr_t page = va & ~(PAGE - 1);
        uint64_t off = p->p_offset & ~(PAGE - 1);
        size_t len = p->p_offset + p->p_filesz - off;
        int mapped = (va - p->p_offset) % PAGE == 0 && page >= *mapped_to &&
            svc(4, 12, page, len, (uint64_t)f->fd, off) != KFAIL;
        if (mapped) {
            *mapped_to = page + round_up(len, PAGE);
        } else if (read_at(f, p->p_offset, (void*)va, p->p_filesz) < 0) {
            return 0;
        }
    }
    // .bss in the last file page (the rest of the region is zeros already).
    if (p->p_memsz > p->p_filesz) {
        uintptr_t from = va + p->p_filesz;
        uintptr_t to = round_up(from, PAGE);
        if (to > va + p->p_memsz) to = va + p->p_memsz;
        if (to > from) memset((void*)from, 0, to - from);
    }
    return 1;
}

// Maps an ELF file's segments into memory. The object isn't in the list
// or relocated yet.
static struct dso* map_object(const char* name, const char* path, struct lfile* f) {
    char* file = f->head;
    size_t len = f->head_len;
    Ehdr* eh = (Ehdr*)file;
    if (len < sizeof(Ehdr) || memcmp(eh->e_ident, "\177ELF", 4) || eh->e_ident[4] != 2 || eh->e_ident[5] != 1) {
        set_error(path, ": not an ELF file", NULL);
        return NULL;
    }
    if (eh->e_machine != EM_AARCH64 || eh->e_type != ET_DYN) {
        set_error(path, ": not a shared library for KOS", NULL);
        return NULL;
    }
    if (eh->e_phoff + (uint64_t)eh->e_phnum * sizeof(Phdr) > len) {
        set_error(path, ": truncated (or its program headers aren't at its start)", NULL);
        return NULL;
    }
    Phdr* ph = (Phdr*)(file + eh->e_phoff);
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (int i = 0; i < eh->e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD) continue;
        if (ph[i].p_offset + ph[i].p_filesz > f->size || ph[i].p_filesz > ph[i].p_memsz) {
            set_error(path, ": a segment is past the end of the file", NULL);
            return NULL;
        }
        uintptr_t s = ph[i].p_vaddr & ~(PAGE - 1), e = round_up(ph[i].p_vaddr + ph[i].p_memsz, PAGE);
        if (s < lo) lo = s;
        if (e > hi) hi = e;
    }
    if (hi <= lo) {
        set_error(path, ": nothing to load", NULL);
        return NULL;
    }
    size_t span = hi - lo;
    char* mem = map(span, 7);
    if (!mem) {
        set_error(path, ": out of memory: ", kernel_error());
        return NULL;
    }
    struct dso* d = alloc(sizeof *d);
    if (!d) {
        unmap(mem, span);
        set_error("out of memory", NULL, NULL);
        return NULL;
    }
    d->base = (uintptr_t)mem - lo;
    d->map = mem;
    d->map_len = span;
    d->lo = (uintptr_t)mem;
    d->hi = (uintptr_t)mem + span;
    d->name = dup_str(name);
    d->path = dup_str(path);
    d->tls_align = 1;
    uintptr_t mapped_to = 0;  // the end of the pages mapped from the file so far
    for (int i = 0; i < eh->e_phnum; i++) {
        Phdr* p = &ph[i];
        if (p->p_type == PT_LOAD) {
            if (!load_segment(d, f, p, &mapped_to)) {
                set_error(path, ": can't read it: ", kernel_error());
                unmap(mem, span);
                return NULL;
            }
        } else if (p->p_type == PT_DYNAMIC) {
            d->dynv = (Dyn*)(d->base + p->p_vaddr);
        } else if (p->p_type == PT_TLS) {
            d->tls_memsz = p->p_memsz;
            d->tls_filesz = p->p_filesz;
            d->tls_align = p->p_align ? p->p_align : 1;
            d->tls_image = (void*)(d->base + p->p_vaddr);
        }
    }
    // Its program headers, for dl_iterate_phdr: in its memory if a segment
    // has them, else a copy.
    d->phnum = eh->e_phnum;
    d->phdr = NULL;
    for (int i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_LOAD && ph[i].p_offset <= eh->e_phoff && eh->e_phoff + eh->e_phnum * sizeof(Phdr) <= ph[i].p_offset + ph[i].p_filesz)
            d->phdr = (Phdr*)(d->base + ph[i].p_vaddr + (eh->e_phoff - ph[i].p_offset));
    if (!d->phdr) {
        d->phdr = alloc(eh->e_phnum * sizeof(Phdr));
        if (d->phdr) memcpy(d->phdr, ph, eh->e_phnum * sizeof(Phdr));
    }
    decode_dynamic(d);
    return d;
}

// LD_DEBUG set: say where each library is loaded (for finding a crash's
// library from its address).
static int debug_loads = -1;
static void hex_to(char* out, uint64_t v) {
    out[0] = '0', out[1] = 'x';
    for (int i = 0; i < 16; i++) out[2 + i] = "0123456789abcdef"[(v >> (60 - 4 * i)) & 15];
    out[18] = 0;
}
static void note_load(struct dso* d) {
    if (debug_loads < 0) debug_loads = env_lookup("LD_DEBUG") != NULL;
    if (!debug_loads) return;
    char a[19], b[19];
    hex_to(a, d->lo);
    hex_to(b, d->hi);
    print("ld.so: ");
    print(a);
    print("..");
    print(b);
    print(" ");
    print(d->path);
    print("\n");
}

static void append(struct dso* d) {
    if (!d->is_main) note_load(d);
    d->prev = tail;
    if (tail) tail->next = d;
    else head = d;
    tail = d;
}

static void remove_dso(struct dso* d) {
    if (d->prev) d->prev->next = d->next;
    else head = d->next;
    if (d->next) d->next->prev = d->prev;
    else tail = d->prev;
}

// Finds and maps library `name`, needed by `by` (NULL for dlopen). An
// already-loaded one is returned as it is.
static struct dso* load_library(const char* name, struct dso* by) {
    struct dso* d = find_loaded(name);
    if (d) return d;
    char path[512];
    struct lfile* file = alloc(sizeof *file);
    if (!file) {
        set_error("out of memory", NULL, NULL);
        return NULL;
    }
    int found;
    if (contains(name, '/')) {
        size_t n = strlen(name);
        if (n >= sizeof path) {
            set_error(name, ": path too long", NULL);
            return NULL;
        }
        memcpy(path, name, n + 1);
        found = open_file(path, file) == 0;
    } else {
        found = search_list(env_lookup("LD_LIBRARY_PATH"), NULL, name, path, file) == 0;
        if (!found && by && by->dynv) {
            uint64_t rp = dyn_get(by, DT_RUNPATH);
            if (!rp) rp = dyn_get(by, DT_RPATH);
            if (rp) {
                // $ORIGIN: the folder `by` is in.
                char origin[256] = "";
                size_t on = strlen(by->path);
                while (on && by->path[on - 1] != '/') on--;
                if (on > 1) on--;
                if (on < sizeof origin) {
                    memcpy(origin, by->path, on);
                    origin[on] = 0;
                }
                found = search_list(by->strtab + rp, origin, name, path, file) == 0;
            }
        }
        if (!found) found = search_list("/.kos/lib:/lib", NULL, name, path, file) == 0;
    }
    if (!found) {
        if (by && !by->is_main) set_error5(name, " (needed by ", by->path, "): not found", NULL);
        else set_error(name, ": not found", NULL);
        return NULL;
    }
    // A different name for one that's loaded (a path to it, say).
    d = find_loaded(path);
    if (d) {
        close_file(file);
        return d;
    }
    d = map_object(name, path, file);
    close_file(file);
    if (!d) return NULL;
    // Another name for a loaded one (its soname, under a different file name).
    uint64_t soname = dyn_get(d, DT_SONAME);
    if (soname) {
        struct dso* same = find_loaded(d->strtab + soname);
        if (same) {
            unload_mapping(d);
            return same;
        }
    }
    append(d);
    return d;
}

// Loads everything `root` and what it loads need, breadth first, filling
// in each one's deps. On failure, the error is set and 0 returned; what
// was loaded stays in the list for the caller to drop.
static int load_deps(struct dso* root) {
    for (struct dso* d = root; d; d = d->next) {
        if (d->deps) continue;
        int n = 0;
        for (Dyn* v = d->dynv; v && v->d_tag != DT_NULL; v++)
            if (v->d_tag == DT_NEEDED) n++;
        d->deps = alloc((n + 1) * sizeof *d->deps);
        if (!d->deps) {
            set_error("out of memory", NULL, NULL);
            return 0;
        }
        for (Dyn* v = d->dynv; v && v->d_tag != DT_NULL; v++) {
            if (v->d_tag != DT_NEEDED) continue;
            struct dso* dep = load_library(d->strtab + v->d_val, d);
            if (!dep) return 0;
            dep->refs++;
            d->deps[d->ndeps++] = dep;
        }
    }
    return 1;
}

// ---- TLS -----------------------------------------------------------------------------------

// Static TLS: every thread's block holds the program's TLS, then each
// startup library's, then TLS_SURPLUS bytes of room that libraries loaded
// later (dlopen) take their thread-local variables from, as glibc does.
// The image threads are made from (tls_image_buf, TLS_SET) covers all of
// it: a dlopen'd library's initial values are copied into it, so threads
// created after the dlopen start with them, and into the calling thread's
// block. Threads that already existed see the library's variables start
// at zero (right for zero-initialised ones, like a current-thread pointer).
#define TLS_SURPLUS 8192
static char* tls_image_buf;
static size_t tls_limit;   // where the room ends, from the thread pointer

// Gives a newly loaded object its place in static TLS.
static int assign_tls(struct dso* d) {
    if (!d->tls_memsz || d->tls_id) return 1;
    if (started) {
        if (d->tls_align > tls_align) {
            set_error(d->path, ": its thread-local variables need more alignment than a library loaded by dlopen can get", NULL);
            return 0;
        }
        size_t offset = round_up(tls_end, d->tls_align);
        if (offset + d->tls_memsz > tls_limit) {
            set_error(d->path, ": not enough room left for its thread-local variables (libraries loaded by dlopen share 8 KiB)", NULL);
            return 0;
        }
        d->tls_offset = offset;
        tls_end = offset + d->tls_memsz;
        d->tls_id = ++next_tls_id;
        return 1;
    }
    if (d->tls_align > tls_align) tls_align = d->tls_align;
    d->tls_offset = round_up(tls_end, d->tls_align);
    tls_end = d->tls_offset + d->tls_memsz;
    d->tls_id = ++next_tls_id;
    return 1;
}

extern void _dl_set_tp(void*);
extern void* _dl_get_tp(void);

// Builds the whole static TLS image (from tp + 16), once everything is
// relocated (TLS initialisers may hold pointers), with the room for later
// libraries after it, gives the first thread a block made from it, and
// tells the kernel, for later threads. (The kernel's block for the
// program's own TLS was copied before relocation, and has no room.)
static void setup_tls(void) {
    if (tls_align < 64) tls_align = 64;  // so dlopen'd libraries can align to 64
    tls_limit = round_up(tls_end, 16) + TLS_SURPLUS;
    size_t size = tls_limit - 16;
    char* image = alloc(size);
    // The first thread's block: its 16-byte control block (zeros), then the image.
    char* block = map(round_up(tls_limit + tls_align, PAGE), 3);
    if (!image || !block) die("out of memory for thread-local storage", NULL, NULL);
    for (struct dso* d = head; d; d = d->next)
        if (d->tls_memsz && d->tls_filesz) memcpy(image + (d->tls_offset - 16), d->tls_image, d->tls_filesz);
    char* tp = (char*)round_up((uintptr_t)block, tls_align);
    memcpy(tp + 16, image, size);
    uint64_t layout[5] = {(uint64_t)image, size, size, tls_align, 16};
    if (svc(0xd, 40, (uint64_t)layout, 0, 0, 0) == KFAIL) die("can't set up thread-local storage: ", kernel_error(), NULL);
    tls_image_buf = image;
    _dl_set_tp(tp);
}

// A dlopen'd library's TLS, once it's relocated: its initial values go
// into the image (for threads made from now on) and the calling thread.
static void install_tls(struct dso* d) {
    if (!d->tls_memsz || !tls_image_buf) return;
    char* at = tls_image_buf + (d->tls_offset - 16);
    char* mine = (char*)_dl_get_tp() + d->tls_offset;
    memset(at, 0, d->tls_memsz);
    memset(mine, 0, d->tls_memsz);
    if (d->tls_filesz) {
        memcpy(at, d->tls_image, d->tls_filesz);
        memcpy(mine, d->tls_image, d->tls_filesz);
    }
}

// ---- relocation ---------------------------------------------------------------------------

extern char _dl_tlsdesc_static[];

static int relocate_table(struct dso* d, Rela* r, size_t size) {
    for (size_t i = 0; i < size / sizeof(Rela); i++) {
        uint32_t type = (uint32_t)r[i].r_info;
        uint32_t symi = (uint32_t)(r[i].r_info >> 32);
        uint64_t* slot = (uint64_t*)(d->base + r[i].r_offset);
        int64_t addend = r[i].r_addend;
        if (type == R_AARCH64_NONE) continue;
        if (type == R_AARCH64_RELATIVE) {
            *slot = d->base + addend;
            continue;
        }
        if (type == R_AARCH64_IRELATIVE) {
            uint64_t (*resolver)(void) = (uint64_t (*)(void))(d->base + addend);
            *slot = resolver();
            continue;
        }
        // The symbol: the object's own for a local one, else looked up.
        struct dso* def = d;
        Sym* sym = symi ? d->syms + symi : NULL;
        const char* name = sym ? d->strtab + sym->st_name : "";
        if (sym && ST_BIND(sym->st_info) != STB_LOCAL) {
            struct found f = lookup(name, d, type == R_AARCH64_COPY);
            if (f.sym) {
                def = f.dso;
                sym = f.sym;
            } else if (ST_BIND(sym->st_info) == STB_WEAK) {
                def = NULL;  // an undefined weak symbol is 0
            } else {
                set_error(d->is_main ? "the program" : d->path, ": symbol not found: ", name);
                return 0;
            }
        }
        uint64_t value = def && sym ? def->base + sym->st_value : 0;
        if (def && sym && ST_TYPE(sym->st_info) == STT_GNU_IFUNC) value = ((uint64_t (*)(void))value)();
        switch (type) {
        case R_AARCH64_ABS64:
        case R_AARCH64_GLOB_DAT:
        case R_AARCH64_JUMP_SLOT:
            *slot = value + addend;
            break;
        case R_AARCH64_COPY:
            if (!def) {
                set_error("the program: COPY of a missing symbol: ", name, NULL);
                return 0;
            }
            memcpy(slot, (void*)value, sym->st_size);
            break;
        case R_AARCH64_TLS_DTPMOD64:
            *slot = def ? def->tls_id : 0;
            break;
        case R_AARCH64_TLS_DTPREL64:
            *slot = (sym ? sym->st_value : 0) + addend;
            break;
        case R_AARCH64_TLS_TPREL64:
            if (def && !def->tls_id) {
                set_error(d->path, ": thread-local symbol in an object without TLS: ", name);
                return 0;
            }
            *slot = def ? def->tls_offset + (sym ? sym->st_value : 0) + addend : 0;
            break;
        case R_AARCH64_TLSDESC:
            if (def && !def->tls_id) {
                set_error(d->path, ": thread-local symbol in an object without TLS: ", name);
                return 0;
            }
            slot[0] = (uint64_t)_dl_tlsdesc_static;
            // No symbol: the object's own TLS, at the addend.
            slot[1] = def ? def->tls_offset + (sym ? sym->st_value : 0) + addend : 0;
            break;
        default: {
            char num[12];
            int n = 0;
            for (uint32_t t = type; n == 0 || t; t /= 10) num[n++] = '0' + t % 10;
            char text[12];
            for (int k = 0; k < n; k++) text[k] = num[n - 1 - k];
            text[n] = 0;
            set_error(d->is_main ? "the program" : d->path, ": unsupported relocation type ", text);
            return 0;
        }
        }
    }
    return 1;
}

// DT_RELR: packed RELATIVE relocations (lld -z pack-relative-relocs).
static void relocate_relr(struct dso* d) {
    uint64_t at = dyn_get(d, DT_RELR), size = dyn_get(d, DT_RELRSZ);
    if (!at) return;
    uint64_t* relr = (uint64_t*)(d->base + at);
    uint64_t* where = NULL;
    for (size_t i = 0; i < size / 8; i++) {
        uint64_t e = relr[i];
        if (!(e & 1)) {
            where = (uint64_t*)(d->base + e);
            *where++ += d->base;
        } else {
            for (int b = 0; (e >>= 1); b++)
                if (e & 1) where[b] += d->base;
            where += 63;
        }
    }
}

static int relocate(struct dso* d) {
    if (d->relocated) return 1;
    relocate_relr(d);
    uint64_t rela = dyn_get(d, DT_RELA), relasz = dyn_get(d, DT_RELASZ);
    uint64_t jmprel = dyn_get(d, DT_JMPREL), pltsz = dyn_get(d, DT_PLTRELSZ);
    if (rela && !relocate_table(d, (Rela*)(d->base + rela), relasz)) return 0;
    if (jmprel && !relocate_table(d, (Rela*)(d->base + jmprel), pltsz)) return 0;
    d->relocated = 1;
    return 1;
}

// Relocates everything not yet relocated, last loaded first (so a
// library's COPY sources and IFUNC resolvers are ready before its users).
static int relocate_all(void) {
    for (struct dso* d = tail; d; d = d->prev)
        if (!relocate(d)) return 0;
    return 1;
}

// ---- initialisers -------------------------------------------------------------------------

static void run_init(struct dso* d) {
    if (d->inited) return;
    d->inited = 1;
    for (int i = 0; i < d->ndeps; i++) run_init(d->deps[i]);
    uint64_t init = dyn_get(d, DT_INIT);
    if (init) ((void (*)(void))(d->base + init))();
    uint64_t arr = dyn_get(d, DT_INIT_ARRAY), n = dyn_get(d, DT_INIT_ARRAYSZ) / 8;
    for (uint64_t i = 0; arr && i < n; i++) {
        void (*fn)(void) = ((void (**)(void))(d->base + arr))[i];
        if (fn && (uintptr_t)fn != (uintptr_t)-1) fn();
    }
}

static void run_fini(struct dso* d) {
    if (!d->inited || d->finied) return;
    d->finied = 1;
    uint64_t arr = dyn_get(d, DT_FINI_ARRAY), n = dyn_get(d, DT_FINI_ARRAYSZ) / 8;
    for (uint64_t i = n; arr && i > 0; i--) {
        void (*fn)(void) = ((void (**)(void))(d->base + arr))[i - 1];
        if (fn && (uintptr_t)fn != (uintptr_t)-1) fn();
    }
    uint64_t fini = dyn_get(d, DT_FINI);
    if (fini) ((void (*)(void))(d->base + fini))();
}

// ---- dlfcn ---------------------------------------------------------------------------------

#define RTLD_NOLOAD 4
#define RTLD_GLOBAL 0x100
#define RTLD_NODELETE 0x1000

static struct dso* main_dso;

static int is_dso(void* h) {
    for (struct dso* d = head; d; d = d->next)
        if (d == h) return 1;
    return 0;
}

// Drops whatever was loaded after `last` (a failed dlopen).
static void drop_after(struct dso* last) {
    while (tail && tail != last) {
        struct dso* d = tail;
        remove_dso(d);
        unload_mapping(d);
    }
}

static void* dl_open(const char* path, int flags) {
    if (!path) return main_dso;
    lock();
    struct dso* d = find_loaded(path);
    if (!d && (flags & RTLD_NOLOAD)) {
        unlock();
        return NULL;
    }
    struct dso* last = tail;
    size_t tls_was = tls_end;
    if (!d) {
        d = load_library(path, NULL);
        if (!d) goto fail;
        d->dlopened = 1;
        if (!load_deps(d)) goto fail;
        for (struct dso* x = last ? last->next : head; x; x = x->next)
            if (!assign_tls(x)) goto fail;
        for (struct dso* x = last ? last->next : head; x; x = x->next) {
            x->global = (flags & RTLD_GLOBAL) != 0;
            x->dlopened = 1;
        }
        if (!relocate_all()) goto fail;
        for (struct dso* x = last ? last->next : head; x; x = x->next) install_tls(x);
    }
    d->refs++;
    if (flags & RTLD_GLOBAL) {
        // It, and what it needs, join the global scope.
        for (struct dso* x = head; x; x = x->next) x->mark = 0;
        mark_tree(d);
        for (struct dso* x = head; x; x = x->next)
            if (x->mark) x->global = 1;
    }
    if (flags & RTLD_NODELETE) d->refs = 1 << 30;
    unlock();
    // Initialisers run unlocked: they may dlopen too.
    run_init(d);
    return d;
fail:
    drop_after(last);
    tls_end = tls_was;
    unlock();
    return NULL;
}

static struct dso* containing(const void* addr) {
    uintptr_t a = (uintptr_t)addr;
    for (struct dso* d = head; d; d = d->next)
        if (a >= d->lo && a < d->hi) return d;
    if (a >= ld_self.lo && a < ld_self.hi) return &ld_self;
    return NULL;
}

static void* dl_sym(void* handle, const char* name, const void* caller) {
    lock();
    struct found f = {0};
    uint32_t gh = gnu_hash(name), sh = sysv_hash(name);
    if (handle == (void*)0) {
        f = lookup(name, containing(caller), 0);
    } else if (handle == (void*)-1) {
        // RTLD_NEXT: the next definition after the caller's object.
        struct dso* me = containing(caller);
        for (struct dso* d = me ? me->next : NULL; d && !f.sym; d = d->next)
            if (d->global) {
                Sym* s = find_in(d, name, gh, sh);
                if (s) f = (struct found){d, s};
            }
    } else if (handle == main_dso) {
        f = lookup(name, main_dso, 0);
    } else if (is_dso(handle)) {
        f = find_in_tree(handle, name, gh, sh);
    } else {
        unlock();
        set_error("dlsym: not a handle from dlopen", NULL, NULL);
        return NULL;
    }
    unlock();
    if (!f.sym) {
        set_error("symbol not found: ", name, NULL);
        return NULL;
    }
    if (ST_TYPE(f.sym->st_info) == STT_TLS) {
        extern void* _dl_get_tp(void);
        return (char*)_dl_get_tp() + f.dso->tls_offset + f.sym->st_value;
    }
    uint64_t v = f.dso->base + f.sym->st_value;
    if (ST_TYPE(f.sym->st_info) == STT_GNU_IFUNC) v = ((uint64_t (*)(void))v)();
    return (void*)v;
}

static void release(struct dso* d) {
    if (--d->refs > 0 || !d->dlopened) return;
    run_fini(d);
    for (int i = 0; i < d->ndeps; i++) release(d->deps[i]);
    remove_dso(d);
    unload_mapping(d);
}

static int dl_close(void* handle) {
    if (handle == main_dso) return 0;
    lock();
    if (!is_dso(handle)) {
        unlock();
        set_error("dlclose: not a handle from dlopen", NULL, NULL);
        return -1;
    }
    struct dso* d = handle;
    // Finalisers run under the lock: dlclose from one is a programming error anyway.
    release(d);
    unlock();
    return 0;
}

static char* dl_error(void) {
    if (!have_error) return NULL;
    have_error = 0;
    return error_buf;
}

typedef struct {
    const char* dli_fname;
    void* dli_fbase;
    const char* dli_sname;
    void* dli_saddr;
} DlInfo;

static int dl_addr(const void* addr, void* out) {
    DlInfo* info = out;
    lock();
    struct dso* d = containing(addr);
    if (!d) {
        unlock();
        return 0;
    }
    info->dli_fname = d->path;
    info->dli_fbase = (void*)d->lo;
    info->dli_sname = NULL;
    info->dli_saddr = NULL;
    uintptr_t best = 0;
    for (size_t i = 1; i < d->nsyms; i++) {
        Sym* s = d->syms + i;
        int type = ST_TYPE(s->st_info);
        if (s->st_shndx == SHN_UNDEF || (type != STT_FUNC && type != STT_OBJECT)) continue;
        uintptr_t at = d->base + s->st_value;
        if (at <= (uintptr_t)addr && at > best && (s->st_size == 0 || (uintptr_t)addr < at + s->st_size || at > best)) {
            best = at;
            info->dli_sname = d->strtab + s->st_name;
            info->dli_saddr = (void*)at;
        }
    }
    unlock();
    return 1;
}

struct phdr_info {
    uint64_t addr;
    const char* name;
    const Phdr* phdr;
    uint16_t phnum;
    unsigned long long adds, subs;
    size_t tls_modid;
    void* tls_data;
};

static int dl_iterate(int (*fn)(void*, size_t, void*), void* data) {
    int r = 0;
    for (struct dso* d = head; d && !r; d = d->next) {
        struct phdr_info info = {d->base, d->is_main ? "" : d->path, d->phdr, (uint16_t)d->phnum, 0, 0, d->tls_id, NULL};
        r = fn(&info, sizeof info, data);
    }
    return r;
}

// dlinfo's link_map for a handle, with its links to its neighbours
// brought up to date.
static void* dl_linkmap(void* handle) {
    lock();
    struct dso* d = handle == (void*)0 ? main_dso : is_dso(handle) ? handle : NULL;
    if (!d) {
        unlock();
        set_error("dlinfo: not a handle from dlopen", NULL, NULL);
        return NULL;
    }
    for (struct dso* x = head; x; x = x->next) {
        x->lm.l_addr = x->base;
        x->lm.l_name = x->path;
        x->lm.l_ld = x->dynv;
        x->lm.l_next = x->next ? &x->next->lm : NULL;
        x->lm.l_prev = x->prev ? &x->prev->lm : NULL;
    }
    unlock();
    return &d->lm;
}

static const struct kos_dl_api api = {KOS_DL_VERSION, dl_open, dl_sym, dl_close, dl_error, dl_addr, dl_iterate, dl_linkmap};

// ---- start ---------------------------------------------------------------------------------

// Called by _dl_start: loads and links the program, returns its entry.
uint64_t dl_main(void) {
    uint64_t info[5];
    if (svc(0xd, 39, (uint64_t)info, 0, 0, 0) == KFAIL || !info[3])
        die("run a program, not the dynamic linker (it's what dynamically linked programs start in)", NULL, NULL);
    // The program, as the kernel loaded it.
    struct dso* m = alloc(sizeof *m);
    if (!m) die("out of memory", NULL, NULL);
    main_dso = m;
    m->is_main = 1;
    m->global = 1;
    m->refs = 1 << 30;
    // Its file, for $ORIGIN in its DT_RUNPATH and for dladdr.
    char exe[256];
    long n = (long)svc(0xd, 42, (uint64_t)exe, sizeof exe - 1, 0, 0);
    exe[n < 0 ? 0 : n > (long)sizeof exe - 1 ? (long)sizeof exe - 1 : n] = 0;
    m->name = dup_str(exe);
    m->path = m->name;
    m->base = info[0];
    m->phdr = (Phdr*)info[1];
    m->phnum = (int)info[2];
    m->lo = UINTPTR_MAX;
    m->tls_align = 1;
    for (int i = 0; i < m->phnum; i++) {
        Phdr* p = &m->phdr[i];
        if (p->p_type == PT_DYNAMIC) m->dynv = (Dyn*)(m->base + p->p_vaddr);
        if (p->p_type == PT_LOAD) {
            if (m->base + p->p_vaddr < m->lo) m->lo = m->base + p->p_vaddr;
            if (m->base + p->p_vaddr + p->p_memsz > m->hi) m->hi = m->base + p->p_vaddr + p->p_memsz;
        }
        if (p->p_type == PT_TLS) {
            // Where its local-exec code expects its TLS: what the kernel made.
            m->tls_memsz = p->p_memsz;
            m->tls_filesz = p->p_filesz;
            m->tls_align = p->p_align ? p->p_align : 1;
            m->tls_image = (void*)(m->base + p->p_vaddr);
        }
    }
    decode_dynamic(m);
    append(m);
    if (m->tls_memsz) {
        size_t a = m->tls_align > 16 ? m->tls_align : 16;
        m->tls_offset = round_up(16, a);
        tls_end = m->tls_offset + m->tls_memsz;
        tls_align = a;
        m->tls_id = 1;
    }
    // This linker, for dladdr.
    ld_self.name = ld_self.path = "/.kos/lib/ld.so";
    ld_self.lo = info[4];
    extern char __ehdr_start[], _end[];
    ld_self.hi = (uintptr_t)_end;
    (void)__ehdr_start;

    if (!load_deps(m)) die(error_buf, NULL, NULL);
    for (struct dso* d = head; d; d = d->next) {
        d->global = 1;
        if (!assign_tls(d)) die(error_buf, NULL, NULL);
    }
    if (!relocate_all()) die(error_buf, NULL, NULL);
    setup_tls();
    // The C library's way to us.
    struct found f = lookup("__kos_dl", m, 0);
    if (f.sym) *(const struct kos_dl_api**)(f.dso->base + f.sym->st_value) = &api;
    started = 1;
    for (struct dso* d = head; d; d = d->next)
        if (!d->is_main) run_init(d);
    run_init(m);
    return info[3];
}
