/*
 * FERS test target: a tiny Windows x64 program with known functions, direct calls,
 * an indirect (function-pointer) call and a string reference. Used to validate the
 * Ghidra export and the FERS importer against ground truth before analysing Fallout4.exe.
 *
 * Build (any OS, using zig as a cross compiler):
 *   pip install ziglang==0.17.1
 *   python -m ziglang cc -target x86_64-windows-gnu -O1 -fno-inline -o fers_test_target.exe fers_test_target.c
 *
 * The integration test checks known entry addresses (e.g. register_archive at 0x140001050), which
 * depend on this exact compiler version and flags.
 */
#include <stdio.h>

typedef int (*handler_fn)(int);

__declspec(noinline) int archive_checksum(const char *name)
{
    int sum = 0;
    while (*name) sum = sum * 31 + *name++;
    return sum;
}

__declspec(noinline) int register_archive(const char *name)
{
    printf("FERS_TEST: registering archive %s\n", name);
    return archive_checksum(name) & 0xFFFF;
}

__declspec(noinline) int double_it(int v) { return v * 2; }
__declspec(noinline) int negate_it(int v) { return -v; }

__declspec(noinline) int dispatch(handler_fn fn, int value)
{
    return fn(value); /* indirect call */
}

int main(int argc, char **argv)
{
    handler_fn table[2] = { double_it, negate_it };
    int id = register_archive("Fallout4 - Textures1.ba2");
    int r = dispatch(table[argc & 1], id);
    printf("result %d\n", r);
    return 0;
}
