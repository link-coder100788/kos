// libffi on KOS (/.kos/lib/libffi.dylib), as an interpreter like a JVM's
// uses it: calling C functions whose types are only known at run time
// (variadic ones too), passing and returning structs and floating point,
// and closures, C function pointers to code made at run time, here as
// qsort's comparison. Prints "ffi ok" if everything worked.
#include <ffi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, ...) do { if (!(cond)) { printf("FAIL: " __VA_ARGS__); printf("\n"); failures++; } } while (0)

struct point {
    double x, y;
    int tag;
};

static double weigh(int a, double b, float c, long long d, char e) {
    return a + b + c + (double)d + e;
}

static struct point midpoint(struct point p, struct point q) {
    struct point m = {(p.x + q.x) / 2, (p.y + q.y) / 2, p.tag + q.tag};
    return m;
}

// The closure's body: qsort's comparison of two ints, descending.
static int calls;
static void compare_descending(ffi_cif* cif, void* ret, void** args, void* user) {
    (void)cif;
    const int* a = *(const int**)args[0];
    const int* b = *(const int**)args[1];
    calls++;
    *(ffi_arg*)ret = (ffi_arg)(*b - *a) * *(int*)user;
}

int main(void) {
    // snprintf(buf, size, "%d %s %.2f", 42, "kos", 2.5): variadic.
    {
        char buf[64];
        char* pbuf = buf;
        size_t size = sizeof buf;
        const char* fmt = "%d %s %.2f";
        int i = 42;
        const char* s = "kos";
        double d = 2.5;
        ffi_type* types[] = {&ffi_type_pointer, &ffi_type_uint64, &ffi_type_pointer, &ffi_type_sint, &ffi_type_pointer, &ffi_type_double};
        void* values[] = {&pbuf, &size, &fmt, &i, &s, &d};
        ffi_cif cif;
        CHECK(ffi_prep_cif_var(&cif, FFI_DEFAULT_ABI, 3, 6, &ffi_type_sint, types) == FFI_OK, "prep variadic");
        ffi_arg r;
        ffi_call(&cif, FFI_FN(snprintf), &r, values);
        CHECK((int)r == 11 && !strcmp(buf, "42 kos 2.50"), "variadic snprintf: %d %s", (int)r, buf);
    }
    // Mixed integer and floating-point arguments.
    {
        int a = 1;
        double b = 2.5;
        float c = 0.25f;
        long long d = 1000000000000LL;
        char e = 3;
        ffi_type* types[] = {&ffi_type_sint, &ffi_type_double, &ffi_type_float, &ffi_type_sint64, &ffi_type_schar};
        void* values[] = {&a, &b, &c, &d, &e};
        ffi_cif cif;
        CHECK(ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 5, &ffi_type_double, types) == FFI_OK, "prep mixed");
        double r = 0;
        ffi_call(&cif, FFI_FN(weigh), &r, values);
        CHECK(r == 1000000000006.75, "mixed arguments: %f", r);
    }
    // Structs by value, in and out.
    {
        ffi_type* fields[] = {&ffi_type_double, &ffi_type_double, &ffi_type_sint, NULL};
        ffi_type point_type = {0, 0, FFI_TYPE_STRUCT, fields};
        struct point p = {1, 2, 3}, q = {3, 6, 4};
        ffi_type* types[] = {&point_type, &point_type};
        void* values[] = {&p, &q};
        ffi_cif cif;
        CHECK(ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 2, &point_type, types) == FFI_OK, "prep struct");
        struct point m;
        ffi_call(&cif, FFI_FN(midpoint), &m, values);
        CHECK(m.x == 2 && m.y == 4 && m.tag == 7, "struct in and out: %f %f %d", m.x, m.y, m.tag);
    }
    // A closure: made at run time, called by qsort like any C function.
    {
        void* code;
        ffi_closure* closure = ffi_closure_alloc(sizeof(ffi_closure), &code);
        CHECK(closure != NULL, "closure_alloc");
        ffi_type* types[] = {&ffi_type_pointer, &ffi_type_pointer};
        ffi_cif cif;
        int sign = 1;
        CHECK(ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 2, &ffi_type_sint, types) == FFI_OK, "prep closure");
        CHECK(ffi_prep_closure_loc(closure, &cif, compare_descending, &sign, code) == FFI_OK, "prep_closure_loc");
        int v[] = {5, 1, 4, 2, 3};
        qsort(v, 5, sizeof v[0], (int (*)(const void*, const void*))code);
        CHECK(v[0] == 5 && v[4] == 1 && calls > 0, "qsort through a closure: %d %d %d %d %d", v[0], v[1], v[2], v[3], v[4]);
        ffi_closure_free(closure);
        // Freed and made again: it's reused.
        void* code2;
        ffi_closure* again = ffi_closure_alloc(sizeof(ffi_closure), &code2);
        CHECK(again == closure, "a freed closure is used again");
        ffi_closure_free(again);
    }
    if (failures) {
        printf("ffi: %d failed\n", failures);
        return 1;
    }
    printf("ffi ok\n");
    return 0;
}
