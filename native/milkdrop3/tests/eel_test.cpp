// Smoke test for the WDL ns-eel2 x86-64 JIT with MilkDrop-style code.
// Usage: eel_test ["r = expression;" ...]   (prints r after each)
#include <cstdio>
#include <cmath>
#include "ns-eel.h"
#include "ns-eel-addfuncs.h"

// the engine registers int() as floor(), as vis_milk2's ns-eel does
static EEL_F NSEEL_CGEN_CALL eel_int(void *, EEL_F *a) { return (EEL_F)floor(*a); }

extern "C" void NSEEL_HOSTSTUB_EnterMutex() {}
extern "C" void NSEEL_HOSTSTUB_LeaveMutex() {}

static const char *DEFAULTS[] = {
    "r = 1 + 0.1*sin(2*3.14);", "r = above(2,1)*2;", "r = if(equal(2,2), sqr(3), 0);",
    "megabuf(5) = 7; gmegabuf(3) = megabuf(5) + 1; r = gmegabuf(3);", "x = 0; loop(10, x = x + 1); r = x;",
    "r = sigmoid(0,1);", "r = band(1,1) + bor(0,1) + bnot(0);", "r = rand(1);", "r = 2^3;", "r = 7 % 4;",
    "r = int(2.7);", "r = sign(-3);", "r = log10(100);", "r = invsqrt(4);", "r = 5 | 2;", "r = 6 & 3;",
    "r = below(1,2) + 3*(1 > 0) ;", "r = exec2(x=3, x*2);", "r = atan2(1,1);", "r = pow(2,10);",
    "r = min(3,4) + max(3,4) + abs(-2);", "r = 1/0;", "r = (x=2; x+1);",
    // MilkDrop 3.40 manual: memory and stack helpers, mouse.x style names
    "megabuf(10)=3; memcpy(20, 10, 1); r = megabuf(20);", "memset(0, 5, 4); r = megabuf(3);",
    "stack_push(5); stack_push(7); a = stack_pop(); r = a + stack_peek(0);",
    "x=1; stack_push(x); y=2; stack_exch(y); r = y;", "mem_set_values(100, 1, 2, 3); r = megabuf(102);",
    "mem_get_values(100, a, b, c); r = c;",
    "megabuf(200)=2; megabuf(201)=3; megabuf(300)=4; megabuf(301)=5; r = mem_multiply_sum(200, 300, 2);",
    "mouse.x = 0.25; r = mouse.x * 2;", nullptr};

int main(int argc, char **argv)
{
    NSEEL_init();
    NSEEL_addfunc_retval("int", 1, NSEEL_PProc_THIS, &eel_int);
    void *gram = nullptr;
    NSEEL_VMCTX vm = NSEEL_VM_alloc();
    NSEEL_VM_SetGRAM(vm, &gram);
    double *r = NSEEL_VM_regvar(vm, "r");
    int fails = 0;
    auto run = [&](const char *code) {
        *r = -12345;
        NSEEL_CODEHANDLE h = NSEEL_code_compile(vm, code, 0);
        if (!h) {
            printf("%-60s COMPILE ERROR: %s\n", code, NSEEL_code_getcodeerror(vm));
            fails++;
            return;
        }
        NSEEL_code_execute(h);
        printf("%-60s r = %g\n", code, *r);
        NSEEL_code_free(h);
    };
    if (argc > 1)
        for (int i = 1; i < argc; i++) run(argv[i]);
    else
        for (int i = 0; DEFAULTS[i]; i++) run(DEFAULTS[i]);

    // Wavedeck loop budget (third_party/WDL/eel2/glue_x86_64_sse.h): a single loop keeps MilkDrop's
    // 1,048,576-iteration cap, nested runaway loops stop when the shared budget is spent.
    auto expect = [&](const char *code, long long budget, double want) {
        NSEEL_loop_budget = budget;
        *r = -12345;
        NSEEL_CODEHANDLE h = NSEEL_code_compile(vm, code, 0);
        if (h) NSEEL_code_execute(h);
        bool ok = h && *r == want;
        printf("%-60s budget %lld: r = %g %s\n", code, budget, *r, ok ? "ok" : "FAIL");
        if (!ok) fails++;
        if (h) NSEEL_code_free(h);
    };
    expect("x = 0; loop(2000000, x = x + 1); r = x;", 1LL << 40, 1048576);
    expect("x = 0; while(x = x + 1; 1); r = x;", 1LL << 40, 1048576);
    expect("x = 0; loop(100, x = x + 1); r = x;", 1000, 100);
    expect("x = 0; loop(5000, x = x + 1); r = x;", 1000, 1000);
    expect("x = 0; while(exec2(y = 0; while(exec2(x = x + 1; y = y + 1, 1)), 1)); r = (x <= 4000);", 4000, 1);
    expect("x = 0; loop(3, loop(4, x = x + 1)); r = x;", 1LL << 20, 12);
    NSEEL_loop_budget = 0x7fffffffffffffffLL;
    NSEEL_VM_free(vm);
    NSEEL_VM_FreeGRAM(&gram);
    printf(fails ? "EEL_FAIL\n" : "EEL_OK\n");
    return fails;
}
