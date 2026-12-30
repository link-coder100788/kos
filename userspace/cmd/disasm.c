// disasm: shows the AArch64 instructions in a program, library or object
// file, with Capstone (ports/capstone, /.kos/lib/libcapstone.dylib).
//
//   disasm FILE           every code section of an ELF file: a program
//                         (/bin's .elf.b64 too), a .dylib, or an object
//                         from `tcc -c` (tcc can't write assembly itself)
//   disasm -s NAME FILE   only that section (.text, .init...)
//   disasm -r FILE        FILE is raw code, not an ELF (-a ADDR: where it
//                         starts; 0 by default)
//   disasm -x WORD...     the instruction words given in hex, as listings
//                         show them (d503201f, 0xd65f03c0...)
//
// Lines are `address: word  instruction`, under `<symbol>:` where a
// function starts. A branch or call to a known address names it
// (`bl 0x1234 <main>`), and in an object file, where calls and addresses
// aren't filled in until linking, each relocation shows on the line after
// its instruction (`R_AARCH64_CALL26 printf`). Data the compiler put among
// the code (marked by $d symbols) is shown as .word.

#include <capstone/capstone.h>
#include <elf.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef SHF_EXECINSTR
#define SHF_EXECINSTR 0x4
#endif

static const char* prog = "disasm";

static void usage(void) {
    fprintf(stderr,
            "usage: %s [-s SECTION] FILE    an ELF program, library or object (tcc -c)\n"
            "       %s -r [-a ADDR] FILE    raw code\n"
            "       %s -x WORD...           instruction words in hex\n",
            prog, prog, prog);
    exit(2);
}

static void* must(void* p) {
    if (!p) {
        fprintf(stderr, "%s: out of memory\n", prog);
        exit(1);
    }
    return p;
}

// ---- reading the file ---------------------------------------------------------

static uint8_t* file_data;
static size_t file_size;

static void load(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "%s: %s: %s\n", prog, path, strerror(errno));
        exit(1);
    }
    size_t cap = 1 << 16;
    file_data = must(malloc(cap));
    size_t n;
    while ((n = fread(file_data + file_size, 1, cap - file_size, f)) > 0) {
        file_size += n;
        if (file_size == cap) {
            cap *= 2;
            file_data = must(realloc(file_data, cap));
        }
    }
    if (ferror(f)) {
        fprintf(stderr, "%s: %s: can't read it\n", prog, path);
        exit(1);
    }
    fclose(f);
}

// KOS keeps most programs as base64 (/bin/ls.elf.b64): decodes the file in
// place if it's that, which "f0VMR" (the encoded "\177ELF") gives away.
static void unbase64(void) {
    if (file_size < 5 || memcmp(file_data, "f0VMR", 5) != 0) return;
    size_t out = 0;
    uint32_t bits = 0;
    int nbits = 0;
    for (size_t i = 0; i < file_size; i++) {
        uint8_t c = file_data[i];
        int v;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
        else if (c >= '0' && c <= '9') v = c - '0' + 52;
        else if (c == '+') v = 62;
        else if (c == '/') v = 63;
        else if (c == '=') break;
        else continue;  // line breaks
        bits = bits << 6 | (uint32_t)v;
        nbits += 6;
        if (nbits >= 8) {
            nbits -= 8;
            file_data[out++] = (uint8_t)(bits >> nbits);
        }
    }
    file_size = out;
}

// Whether [off, off + len) is inside the file.
static int in_file(uint64_t off, uint64_t len) {
    return off <= file_size && len <= file_size - off;
}

// ---- symbols, mapping symbols and relocations ----------------------------------

typedef struct {
    uint64_t addr;
    uint64_t size;  // 0: not known
    const char* name;
} Label;

typedef struct {
    uint64_t addr;
    int data;  // 1 from a $d, 0 from a $x
} Mapping;

typedef struct {
    uint64_t offset;
    uint32_t type;
    const char* name;
    int64_t addend;
} Reloc;

static Label* labels;     // functions and other named places, by address
static size_t nlabels;
static Label* targets;    // every section's labels, for naming branch targets
static size_t ntargets;
static Mapping* maps;
static size_t nmaps;
static Reloc* relocs;
static size_t nrelocs;

static int by_addr(const void* a, const void* b) {
    uint64_t x = ((const Label*)a)->addr, y = ((const Label*)b)->addr;
    return x < y ? -1 : x > y;
}

static int map_by_addr(const void* a, const void* b) {
    uint64_t x = ((const Mapping*)a)->addr, y = ((const Mapping*)b)->addr;
    return x < y ? -1 : x > y;
}

static int reloc_by_offset(const void* a, const void* b) {
    uint64_t x = ((const Reloc*)a)->offset, y = ((const Reloc*)b)->offset;
    return x < y ? -1 : x > y;
}

static const char* reloc_name(uint32_t type) {
    switch (type) {
    case 0: return "R_AARCH64_NONE";
    case 257: return "R_AARCH64_ABS64";
    case 258: return "R_AARCH64_ABS32";
    case 259: return "R_AARCH64_ABS16";
    case 260: return "R_AARCH64_PREL64";
    case 261: return "R_AARCH64_PREL32";
    case 262: return "R_AARCH64_PREL16";
    case 263: return "R_AARCH64_MOVW_UABS_G0";
    case 264: return "R_AARCH64_MOVW_UABS_G0_NC";
    case 265: return "R_AARCH64_MOVW_UABS_G1";
    case 266: return "R_AARCH64_MOVW_UABS_G1_NC";
    case 267: return "R_AARCH64_MOVW_UABS_G2";
    case 268: return "R_AARCH64_MOVW_UABS_G2_NC";
    case 269: return "R_AARCH64_MOVW_UABS_G3";
    case 273: return "R_AARCH64_LD_PREL_LO19";
    case 274: return "R_AARCH64_ADR_PREL_LO21";
    case 275: return "R_AARCH64_ADR_PREL_PG_HI21";
    case 276: return "R_AARCH64_ADR_PREL_PG_HI21_NC";
    case 277: return "R_AARCH64_ADD_ABS_LO12_NC";
    case 278: return "R_AARCH64_LDST8_ABS_LO12_NC";
    case 279: return "R_AARCH64_TSTBR14";
    case 280: return "R_AARCH64_CONDBR19";
    case 282: return "R_AARCH64_JUMP26";
    case 283: return "R_AARCH64_CALL26";
    case 284: return "R_AARCH64_LDST16_ABS_LO12_NC";
    case 285: return "R_AARCH64_LDST32_ABS_LO12_NC";
    case 286: return "R_AARCH64_LDST64_ABS_LO12_NC";
    case 299: return "R_AARCH64_LDST128_ABS_LO12_NC";
    case 311: return "R_AARCH64_ADR_GOT_PAGE";
    case 312: return "R_AARCH64_LD64_GOT_LO12_NC";
    case 1024: return "R_AARCH64_COPY";
    case 1025: return "R_AARCH64_GLOB_DAT";
    case 1026: return "R_AARCH64_JUMP_SLOT";
    case 1027: return "R_AARCH64_RELATIVE";
    default: return NULL;
    }
}

// A NUL-terminated string at `off` in the string table [base, base + size),
// or "" if it runs off the end.
static const char* str_at(uint64_t base, uint64_t size, uint64_t off) {
    if (off >= size || !in_file(base, size)) return "";
    const char* s = (const char*)file_data + base + off;
    if (!memchr(s, 0, size - off)) return "";
    return s;
}

// ---- printing -------------------------------------------------------------------

static csh cs;

// The label at or before addr, for `<name+off>`.
static const Label* label_before(const Label* list, size_t n, uint64_t addr) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (list[mid].addr <= addr) lo = mid + 1;
        else hi = mid;
    }
    return lo ? &list[lo - 1] : NULL;
}

static void print_target(uint64_t addr) {
    const Label* l = label_before(targets, ntargets, addr);
    if (!l) return;
    if (l->addr == addr) printf(" <%s>", l->name);
    else if (addr - l->addr < l->size) printf(" <%s+0x%llx>", l->name, (unsigned long long)(addr - l->addr));
}

// Whether the instruction is a branch or call to an address (an immediate).
static int branch_target(const cs_insn* insn, uint64_t* out) {
    if (!insn->detail) return 0;
    int jumps = 0;
    for (int g = 0; g < insn->detail->groups_count; g++) {
        uint8_t grp = insn->detail->groups[g];
        if (grp == CS_GRP_JUMP || grp == CS_GRP_CALL || grp == CS_GRP_BRANCH_RELATIVE) jumps = 1;
    }
    if (!jumps) return 0;
    const cs_arm64* a = &insn->detail->arm64;
    for (int i = a->op_count - 1; i >= 0; i--) {
        if (a->operands[i].type == ARM64_OP_IMM) {
            *out = (uint64_t)a->operands[i].imm;
            return 1;
        }
    }
    return 0;
}

// Disassembles code[0, size), which is at `addr`. Labels, $d/$x mappings
// and relocations, if any, are sorted and relative to `addr`'s space.
static void disassemble(const uint8_t* code, size_t size, uint64_t addr) {
    cs_insn* insn = must(cs_malloc(cs));
    size_t li = 0, mi = 0, ri = 0;
    int data = 0;
    size_t off = 0;
    while (off < size) {
        uint64_t at = addr + off;
        while (li < nlabels && labels[li].addr < at) li++;
        int first_label = 1;
        while (li < nlabels && labels[li].addr == at) {
            // A label repeated (a function and its alias) shows once each.
            printf("%s%016llx <%s>:\n", first_label && off ? "\n" : "", (unsigned long long)at, labels[li].name);
            first_label = 0;
            li++;
        }
        while (mi < nmaps && maps[mi].addr <= at) data = maps[mi++].data;
        size_t left = size - off;
        if (left < 4) {
            // A tail too short for an instruction.
            printf("%8llx:  ", (unsigned long long)at);
            for (size_t i = 0; i < left; i++) printf("%02x", code[off + i]);
            printf("      .byte\n");
            break;
        }
        uint32_t word = (uint32_t)code[off] | (uint32_t)code[off + 1] << 8 | (uint32_t)code[off + 2] << 16 | (uint32_t)code[off + 3] << 24;
        printf("%8llx:  %08x  ", (unsigned long long)at, word);
        const uint8_t* p = code + off;
        size_t n = 4;
        uint64_t a = at;
        while (ri < nrelocs && relocs[ri].offset < at) ri++;
        // A branch with a relocation goes where that says, once linked.
        int relocated = ri < nrelocs && relocs[ri].offset < at + 4;
        if (data) {
            printf(".word   0x%08x\n", word);
        } else if (cs_disasm_iter(cs, &p, &n, &a, insn)) {
            if (insn->op_str[0]) printf("%-7s %s", insn->mnemonic, insn->op_str);
            else printf("%s", insn->mnemonic);
            uint64_t t;
            if (!relocated && branch_target(insn, &t)) print_target(t);
            printf("\n");
        } else {
            printf(".inst   0x%08x   // not an instruction\n", word);
        }
        for (; ri < nrelocs && relocs[ri].offset < at + 4; ri++) {
            const char* rn = reloc_name(relocs[ri].type);
            printf("%8s   ", "");
            if (rn) printf("%s", rn);
            else printf("relocation %u", relocs[ri].type);
            printf(" %s", relocs[ri].name);
            if (relocs[ri].addend > 0) printf("+0x%llx", (unsigned long long)relocs[ri].addend);
            else if (relocs[ri].addend < 0) printf("-0x%llx", (unsigned long long)-relocs[ri].addend);
            printf("\n");
        }
        off += 4;
    }
    cs_free(insn, 1);
}

// ---- ELF files ------------------------------------------------------------------

static const Elf64_Ehdr* ehdr;
static const Elf64_Shdr* shdrs;
static size_t nshdrs;

static const char* section_name(const Elf64_Ehdr* eh, size_t i) {
    if (eh->e_shstrndx >= nshdrs) return "";
    const Elf64_Shdr* names = &shdrs[eh->e_shstrndx];
    return str_at(names->sh_offset, names->sh_size, shdrs[i].sh_name);
}

// The symbol table: .symtab, or .dynsym for a stripped program or library.
static const Elf64_Shdr* symbol_table(void) {
    const Elf64_Shdr* dyn = NULL;
    for (size_t i = 0; i < nshdrs; i++) {
        if (shdrs[i].sh_type == SHT_SYMTAB) return &shdrs[i];
        if (shdrs[i].sh_type == SHT_DYNSYM) dyn = &shdrs[i];
    }
    return dyn;
}

// Symbols' names, for relocations: a section symbol is named for its section.
static const char* symbol_name(const Elf64_Ehdr* eh, const Elf64_Shdr* symtab, uint64_t index) {
    if (!symtab || symtab->sh_entsize != sizeof(Elf64_Sym) || index >= symtab->sh_size / sizeof(Elf64_Sym)) return "?";
    const Elf64_Sym* sym = (const Elf64_Sym*)(file_data + symtab->sh_offset) + index;
    const char* name = "";
    if (symtab->sh_link < nshdrs) name = str_at(shdrs[symtab->sh_link].sh_offset, shdrs[symtab->sh_link].sh_size, sym->st_name);
    if (!*name && ELF64_ST_TYPE(sym->st_info) == 3 /* STT_SECTION */ && sym->st_shndx < nshdrs) return section_name(eh, sym->st_shndx);
    return *name ? name : "?";
}

// A linked program's or library's calls to other libraries go through
// stubs in .plt, one for each of .rela.plt's relocations, in order, after
// a 32-byte header (lld's and GNU ld's layout): names them `name@plt`.
static void add_plt(size_t section, int whole_file) {
    size_t plt = 0, rela = 0;
    for (size_t i = 1; i < nshdrs; i++) {
        const char* name = section_name(ehdr, i);
        if (!strcmp(name, ".plt")) plt = i;
        else if (!strcmp(name, ".rela.plt") && shdrs[i].sh_type == SHT_RELA) rela = i;
    }
    if (!plt || !rela || shdrs[rela].sh_entsize != sizeof(Elf64_Rela) || !in_file(shdrs[rela].sh_offset, shdrs[rela].sh_size)) return;
    const Elf64_Shdr* rsyms = shdrs[rela].sh_link < nshdrs ? &shdrs[shdrs[rela].sh_link] : NULL;
    size_t n = shdrs[rela].sh_size / sizeof(Elf64_Rela);
    const Elf64_Rela* r = (const Elf64_Rela*)(file_data + shdrs[rela].sh_offset);
    if (32 + 16 * (uint64_t)n > shdrs[plt].sh_size) return;  // not that layout
    if (whole_file) targets = must(realloc(targets, (ntargets + n + 1) * sizeof *targets));
    if (section == plt) labels = must(realloc(labels, (nlabels + n + 1) * sizeof *labels));
    for (size_t j = 0; j < n; j++) {
        const char* sym = symbol_name(ehdr, rsyms, ELF64_R_SYM(r[j].r_info));
        char* name = must(malloc(strlen(sym) + 5));
        strcpy(name, sym);
        strcat(name, "@plt");
        Label l = {shdrs[plt].sh_addr + 32 + 16 * j, 16, name};
        if (whole_file) targets[ntargets++] = l;
        if (section == plt) labels[nlabels++] = l;
    }
}

// Collects the section's labels and $d/$x marks, and, for all sections,
// the targets branches can name.
static void collect_symbols(const Elf64_Shdr* symtab, size_t section, int whole_file) {
    nlabels = nmaps = 0;
    if (!symtab || symtab->sh_entsize != sizeof(Elf64_Sym) || !in_file(symtab->sh_offset, symtab->sh_size) || symtab->sh_link >= nshdrs) return;
    const Elf64_Sym* syms = (const Elf64_Sym*)(file_data + symtab->sh_offset);
    size_t n = symtab->sh_size / sizeof(Elf64_Sym);
    const Elf64_Shdr* strtab = &shdrs[symtab->sh_link];
    labels = must(realloc(labels, (n + 1) * sizeof *labels));
    maps = must(realloc(maps, (n + 1) * sizeof *maps));
    if (whole_file) {
        targets = must(malloc((n + 1) * sizeof *targets));
        ntargets = 0;
    }
    for (size_t i = 1; i < n; i++) {
        const Elf64_Sym* s = &syms[i];
        if (s->st_shndx == SHN_UNDEF || s->st_shndx >= nshdrs) continue;
        int type = ELF64_ST_TYPE(s->st_info);
        if (type != STT_FUNC && type != 0 /* NOTYPE */ && type != 1 /* OBJECT */) continue;
        const char* name = str_at(strtab->sh_offset, strtab->sh_size, s->st_name);
        if (!*name) continue;
        // In an object file a symbol's value is its offset in its section;
        // in a program, its address. Either way it's in the section's space.
        uint64_t addr = s->st_value;
        if (name[0] == '$') {
            if (s->st_shndx == section && (name[1] == 'd' || name[1] == 'x') && (name[2] == 0 || name[2] == '.'))
                maps[nmaps++] = (Mapping){addr, name[1] == 'd'};
            continue;
        }
        if (s->st_shndx == section) labels[nlabels++] = (Label){addr, s->st_size, name};
        if (whole_file && (shdrs[s->st_shndx].sh_flags & SHF_EXECINSTR)) targets[ntargets++] = (Label){addr, s->st_size, name};
    }
    add_plt(section, whole_file);
    qsort(labels, nlabels, sizeof *labels, by_addr);
    qsort(maps, nmaps, sizeof *maps, map_by_addr);
    if (whole_file) qsort(targets, ntargets, sizeof *targets, by_addr);
}

// The relocations that apply to the section (an object file's .rela.text).
static void collect_relocs(const Elf64_Ehdr* eh, const Elf64_Shdr* symtab, size_t section) {
    nrelocs = 0;
    for (size_t i = 0; i < nshdrs; i++) {
        const Elf64_Shdr* sh = &shdrs[i];
        if (sh->sh_type != SHT_RELA || sh->sh_info != section || sh->sh_entsize != sizeof(Elf64_Rela) || !in_file(sh->sh_offset, sh->sh_size)) continue;
        const Elf64_Shdr* rsyms = sh->sh_link < nshdrs ? &shdrs[sh->sh_link] : symtab;
        size_t n = sh->sh_size / sizeof(Elf64_Rela);
        relocs = must(realloc(relocs, (nrelocs + n) * sizeof *relocs));
        const Elf64_Rela* r = (const Elf64_Rela*)(file_data + sh->sh_offset);
        for (size_t j = 0; j < n; j++) {
            relocs[nrelocs++] = (Reloc){
                .offset = r[j].r_offset,
                .type = (uint32_t)ELF64_R_TYPE(r[j].r_info),
                .name = symbol_name(eh, rsyms, ELF64_R_SYM(r[j].r_info)),
                .addend = r[j].r_addend,
            };
        }
    }
    qsort(relocs, nrelocs, sizeof *relocs, reloc_by_offset);
}

static int has_interp(const Elf64_Ehdr* eh) {
    if (eh->e_phentsize != sizeof(Elf64_Phdr) || !in_file(eh->e_phoff, (uint64_t)eh->e_phnum * sizeof(Elf64_Phdr))) return 0;
    const Elf64_Phdr* ph = (const Elf64_Phdr*)(file_data + eh->e_phoff);
    for (size_t i = 0; i < eh->e_phnum; i++)
        if (ph[i].p_type == PT_INTERP) return 1;
    return 0;
}

static int disassemble_elf(const char* path, const char* only) {
    if (file_size < sizeof(Elf64_Ehdr)) {
        fprintf(stderr, "%s: %s: cut short: too small for an ELF header\n", prog, path);
        return 1;
    }
    const Elf64_Ehdr* eh = (const Elf64_Ehdr*)file_data;
    if (eh->e_ident[EI_CLASS] != ELFCLASS64 || eh->e_ident[EI_DATA] != ELFDATA2LSB || eh->e_machine != EM_AARCH64) {
        fprintf(stderr, "%s: %s: not a 64-bit little-endian AArch64 ELF\n", prog, path);
        return 1;
    }
    if (eh->e_shentsize != sizeof(Elf64_Shdr) || !in_file(eh->e_shoff, (uint64_t)eh->e_shnum * sizeof(Elf64_Shdr)) || eh->e_shnum == 0) {
        fprintf(stderr, "%s: %s: has no section headers (try -r)\n", prog, path);
        return 1;
    }
    ehdr = eh;
    shdrs = (const Elf64_Shdr*)(file_data + eh->e_shoff);
    nshdrs = eh->e_shnum;
    const Elf64_Shdr* symtab = symbol_table();
    collect_symbols(symtab, (size_t)-1, 1);
    // A position-independent program is ET_DYN like a library, but has an
    // interpreter (ld.so) to start it.
    const char* kind = eh->e_type == ET_REL ? "object file" : eh->e_type == ET_DYN && !has_interp(eh) ? "library" : "program";
    printf("%s: AArch64 %s\n", path, kind);
    int shown = 0;
    for (size_t i = 1; i < nshdrs; i++) {
        const Elf64_Shdr* sh = &shdrs[i];
        const char* name = section_name(eh, i);
        if (only ? strcmp(name, only) != 0 : !(sh->sh_flags & SHF_EXECINSTR)) continue;
        if (sh->sh_type == SHT_NOBITS || !in_file(sh->sh_offset, sh->sh_size)) {
            fprintf(stderr, "%s: %s: section %s has nothing in the file\n", prog, path, name);
            continue;
        }
        shown++;
        printf("\nsection %s (%llu bytes)\n\n", name, (unsigned long long)sh->sh_size);
        collect_symbols(symtab, i, 0);
        // An object file's relocations are by offset in the section, as
        // are its symbols: both match an address of 0 + offset.
        collect_relocs(eh, symtab, i);
        disassemble(file_data + sh->sh_offset, sh->sh_size, sh->sh_addr);
    }
    if (!shown) {
        if (only) fprintf(stderr, "%s: %s: no section called %s\n", prog, path, only);
        else fprintf(stderr, "%s: %s: no code sections\n", prog, path);
        return 1;
    }
    return 0;
}

// ---- main -----------------------------------------------------------------------

static int parse_hex(const char* s, uint64_t* out) {
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) s += 2;
    if (!*s) return 0;
    char* end;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 16);
    if (*end || errno) return 0;
    *out = v;
    return 1;
}

int main(int argc, char** argv) {
    const char* only = NULL;
    int raw = 0, words = 0;
    uint64_t base = 0;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char* a = argv[i];
        if (!strcmp(a, "--")) {
            i++;
            break;
        } else if (!strcmp(a, "-r")) {
            raw = 1;
        } else if (!strcmp(a, "-x")) {
            words = 1;
            i++;
            break;
        } else if (!strcmp(a, "-s") && i + 1 < argc) {
            only = argv[++i];
        } else if (!strcmp(a, "-a") && i + 1 < argc) {
            if (!parse_hex(argv[++i], &base)) {
                fprintf(stderr, "%s: -a wants an address in hex, not %s\n", prog, argv[i]);
                return 2;
            }
        } else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage();
        } else {
            fprintf(stderr, "%s: unknown option %s\n", prog, a);
            usage();
        }
    }
    if (cs_open(CS_ARCH_ARM64, CS_MODE_ARM, &cs) != CS_ERR_OK) {
        fprintf(stderr, "%s: Capstone won't start: %s\n", prog, cs_strerror(cs_errno(cs)));
        return 1;
    }
    cs_option(cs, CS_OPT_DETAIL, CS_OPT_ON);
    int status = 0;
    if (words) {
        if (i >= argc) usage();
        size_t n = (size_t)(argc - i);
        uint8_t* code = must(malloc(n * 4));
        for (size_t k = 0; k < n; k++) {
            uint64_t w;
            if (!parse_hex(argv[i + k], &w) || w > 0xffffffffu) {
                fprintf(stderr, "%s: %s isn't a 32-bit instruction word in hex\n", prog, argv[i + k]);
                return 2;
            }
            for (int b = 0; b < 4; b++) code[k * 4 + b] = (uint8_t)(w >> (8 * b));
        }
        disassemble(code, n * 4, base);
    } else {
        if (i + 1 != argc) usage();
        load(argv[i]);
        if (!raw) unbase64();
        if (!raw && file_size >= 4 && !memcmp(file_data, ELFMAG, SELFMAG)) {
            status = disassemble_elf(argv[i], only);
        } else if (raw) {
            disassemble(file_data, file_size, base);
        } else {
            fprintf(stderr, "%s: %s: not an ELF file (-r disassembles raw code)\n", prog, argv[i]);
            status = 1;
        }
    }
    cs_close(&cs);
    return status;
}
