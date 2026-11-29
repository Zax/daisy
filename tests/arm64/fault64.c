/* A fault in the middle of a loop inside __try: the handler must see the state at the faulting instruction (three
   stores done, the fourth faulting), and the __except block continues from there. Windows prints
   "access loop 103 10 11 12 0" (fault64.expect). diff.sh compares each path's output with that file. */
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
int printf(const char *, ...);
unsigned long _exception_code(void);
static int g_cells[4];
__attribute__((noinline)) static volatile int *cell(int i) { return i == 3 ? (volatile int *)0x1230 : &g_cells[i < 3 ? i : 3]; }
__attribute__((noinline)) static void poke(volatile int *p, int v) { *p = v; }
int main(void) {
    volatile int done = 0;
    __try { for (int i = 0; i < 5; i++) { poke(cell(i), 10 + i); done = i + 1; } } __except (_exception_code() == 0xc0000005 ? 1 : 0) { done += 100; }
    printf("access loop %d %d %d %d %d\n", done, g_cells[0], g_cells[1], g_cells[2], g_cells[3]);
    return 0;
}
void mainCRTStartup(void) { ExitProcess((unsigned)main()); }
