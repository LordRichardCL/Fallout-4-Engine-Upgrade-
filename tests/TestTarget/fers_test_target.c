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
#include <windows.h>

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

/* Phase 4 ground truth (only main changed, so the functions above keep their addresses):
 * - g_handlers: a read-only table of function pointers, shaped like a C++ vtable. The integration
 *   test labels it "vftable" in a class namespace to stand in for MSVC RTTI (this is C, so there is no real RTTI).
 * - g_last_result: a global written by main.
 * - HeapAlloc/HeapFree: imported Win32 heap calls (memory-management evidence; unlike malloc they cannot be optimised away). */
static handler_fn const g_handlers[2] = { double_it, negate_it };
int g_last_result;

/* Phase 5 ground truth: FormID / plugin-index manipulation, written the way engine code does it
 * (high byte = plugin index, 0xFE = light plugin, 12-bit light index and local ID). Defined after main
 * so every address above stays unchanged. */
unsigned plugin_index_of(unsigned formid);
unsigned make_form_id(unsigned index, unsigned local);

/* Phase 7 ground truth: a function whose loop branches back INTO its first 5 bytes, so an entry detour
 * there would be unsafe. Written in assembly so the compiler cannot move the loop label. */
unsigned loop_into_prologue(unsigned v);

int main(int argc, char **argv)
{
    int id = register_archive("Fallout4 - Textures1.ba2");
    int r = dispatch(g_handlers[argc & 1], id);
    HANDLE heap = GetProcessHeap();
    void *scratch = HeapAlloc(heap, 0, 64);
    g_last_result = r + (scratch != NULL) + (int)plugin_index_of(make_form_id((unsigned)argc, (unsigned)id))
                    + (int)loop_into_prologue((unsigned)argc);
    HeapFree(heap, 0, scratch);
    printf("result %d\n", g_last_result);
    return 0;
}

__declspec(noinline) unsigned plugin_index_of(unsigned formid)
{
    if ((formid >> 24) == 0xFE)                      /* light plugin: FE xxx yyy */
        return 0xFE000u | ((formid >> 12) & 0xFFFu);
    return formid >> 24;                              /* full plugin index */
}

__declspec(noinline) unsigned make_form_id(unsigned index, unsigned local)
{
    if (index > 0xFD)                                 /* beyond the full-plugin range: light encoding */
        return 0xFE000000u | ((index & 0xFFFu) << 12) | (local & 0xFFFu);
    return (index << 24) | (local & 0xFFFFFFu);
}

/* xor eax,eax (2 bytes) ; 1: inc eax ; shr ecx,1 ; jnz 1b ; ret  -- the jnz targets entry+2. */
__attribute__((naked, noinline)) unsigned loop_into_prologue(unsigned v)
{
    __asm__ volatile(
        "xorl %eax, %eax\n"
        "1:\n"
        "incl %eax\n"
        "shrl $1, %ecx\n"
        "jnz 1b\n"
        "ret\n");
}
