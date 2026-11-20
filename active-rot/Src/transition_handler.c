//
// Created by lorych on 16.03.26.
//

#include "../Inc/transition_handler.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "app-fw-update.h"
#include "stm32l4xx_hal.h"
#include "stm32l476xx.h"
#include "config/addresses/conf-addr.h"
#include "stm32l4xx_hal_gpio.h"
#include "uart-tx-driver.h"
#include "uart_handler.h"
#include "config/eval-config.h"
#include "cycle-measurements.h"

extern uint32_t _sram_code_start;
extern uint32_t _sram_code_end;
extern uint32_t _sram_code_load;

#define IRQ_NONE  0xFFu
#define MAX_NEST  4

typedef enum {
    CTX_APP_MAIN = 0,
    CTX_APP_IRQ,
    CTX_AROT_WORKER,
    CTX_BOOT_MAIN
} fw_ctx_type_t;

typedef struct {
    uint32_t      psp;         // PSP when this context is active
    uint32_t      exc_return;  // EXC_RETURN to resume this context
    uint32_t      control;     // CONTROL value (Thread mode config)
    fw_ctx_type_t type;
    uint8_t       irqn;        // external IRQ number (0..), valid for APP_IRQ
    uint8_t       prio;        // NVIC preempt priority for APP_IRQ
    uint32_t      tick_budget; // SysTick ticks allowed (timeout) for APP_IRQ
    uint32_t      tick_used;   // ticks consumed so far
} fw_ctx_t;

static fw_ctx_t g_ctx_stack[MAX_NEST + 1];
static uint8_t  g_ctx_depth = 0;  // index of current context in g_ctx_stack
static uint8_t  g_arot_uart_worker_running = 0;

//extern uint8_t _app_irq_stack_start[];
extern uint8_t _app_irq_stack_end[];
extern uint8_t _arot_worker_stack_end[];

/**
 * Load code defined in section ".ramcode" into RAM
 */
static void load_code_into_ramcode_section()
{
    uint32_t *src = &_sram_code_load;
    uint32_t *dst = &_sram_code_start;
    while (dst < &_sram_code_end) {
        *dst++ = *src++;
    }
}

__attribute__((noreturn))
static void update_idle_loop(void)
{
    for (;;) {
        __WFI();   // sleep until UART / other bootloader IRQs
    }
}

/**
 * Convert preempt priority (0..(2^__NVIC_PRIO_BITS - 1)) to BASEPRI encoding
 * @param preempt_prio
 * @return
 */
static inline uint32_t convert_to_basepri(uint8_t preempt_prio)
{
    return (uint32_t)preempt_prio << (8u - __NVIC_PRIO_BITS);
}

/**
 * Set BASEPRI
 * @param basepri
 */
static inline void set_BASEPRI(uint32_t basepri)
{
    __set_BASEPRI(basepri);  // CMSIS intrinsic: mrs/msr BASEPRI
    __ISB();
}

/**
 * Get preempt priority for an external IRQn (0-based)
 * @param irqn
 * @return
 */
static inline uint8_t get_irq_preempt_prio(uint8_t irqn)
{
    // NVIC->IP[irqn] uses upper __NVIC_PRIO_BITS bits
    uint8_t raw = NVIC->IP[irqn];
    return (uint8_t)(raw >> (8u - __NVIC_PRIO_BITS));
}

/**
 * Init Transiton Handler before booting App. Initializes the first context frame on the context stack
 * @param app_psp_initial Initial Process Stack Pointer to be used by the application
 */
void init_transition_handler(uint32_t app_psp_initial)
{
    fw_ctx_t *ctx = &g_ctx_stack[0];

    ctx->psp        = app_psp_initial;   // main thread PSP
    ctx->exc_return = 0xFFFFFFFDu;       // return to Thread, use PSP
    ctx->irqn       = IRQ_NONE;
    ctx->control = (1u << 1) | (1u << 0); // Thread, PSP, unprivileged
    ctx->tick_budget = 0;
    ctx->type = CTX_APP_MAIN;
    ctx->prio = 0;
    ctx->tick_used = 0;

    g_ctx_depth     = 0;
    __set_BASEPRI(0);                    // allow all IRQs
}

/**
 * Boot App.
 * Sets PSP, enables IRQs and enters unprivileged execution before booting the app.
 * @param psp PSP to be used for App
 * @param jump_address Address to jump to. Should be set to the start address of App plus 4
 */
__attribute__((section(".ram_code"), noinline, noreturn))
void execute_jump_into_app(uint32_t psp, uint32_t jump_address) {
    // set PSP to app initial SP
    __set_PSP(psp);

    // Enable IRQ
    __enable_irq();

    // Thread mode: use PSP, unprivileged
    uint32_t control = 0;
    control |= (1U << 1); // SPSEL = 1 -> PSP for Thread
    control |= (1U << 0); // nPRIV = 1 -> unprivileged
    __set_CONTROL(control);
    __ISB();

    // jump to app reset handler in Thread mode, unprivileged
    ((void (*)(void))jump_address)();
    while (1){}
}

/**
 * Boot the application.
 * Also initializes the transition handler and enables interrupts.
 */
void boot_app(void) {
    load_code_into_ramcode_section();

    uint32_t *app_vtor = (uint32_t *)APP_CODE_START;
    uint32_t app_sp    = app_vtor[0];
    uint32_t app_pc    = app_vtor[1];

    init_transition_handler(app_sp);

    execute_jump_into_app(app_sp, app_pc);
}

/**
 * Enter Application IRQ Handler in unprivileged thread mode.
 * Runs in Thread mode, unprivileged.
 * @param user_handler pointer to the app ISR.
 */
__attribute__((section(".ram_code"), noinline, noreturn))
void enter_app_irq_thread(void (*user_handler)(void)) {
    user_handler();  // call application handler (unprivileged)
    __asm volatile("svc %0\n b .\n" :: "I"(SVC_APP_IRQ_RETURN) : "memory");    // issue SVC to return to ARoT. does not return
    while (1) {}
}

/**
 * Get irq handler address from the app's vector table
 * @param irqn irq number
 * @param app_address
 * @return address
 */
static inline void (*get_app_irq_handler(uint8_t irqn, uint32_t app_address))(void)
{
    uint32_t *vt = (uint32_t *)app_address;
    // external IRQn corresponds to vector index = 16 + irqn
    uint32_t handler = vt[16u + irqn];
    return (void (*)(void))handler;
}

// Timeout in SysTick ticks for a given app IRQ (tune as needed)
static uint32_t get_app_irq_timeout_ticks(uint8_t irqn)
{
    (void)irqn;
    return 100;   // example: 100 SysTick periods
}

/**
 * Build HW frame for entering enter_app_irq_thread(user_handler) on IRQ stack
 * @param irqn irq number
 */
static uint32_t build_app_irq_stack_frame(uint8_t irqn)
{
    if (g_ctx_depth >= MAX_NEST)
        while (1) { }

    fw_ctx_t *next = &g_ctx_stack[++g_ctx_depth];

    next->type        = CTX_APP_IRQ;
    next->irqn        = irqn;
    next->prio        = get_irq_preempt_prio(irqn);
    next->tick_budget = get_app_irq_timeout_ticks(irqn);
    next->tick_used   = 0;
    next->control     = (1u << 1) | (1u << 0); // Thread, PSP, unprivileged
    next->exc_return  = 0xFFFFFFFDu;

    // Find base SP for app IRQ stack
    uint32_t base_sp = (uint32_t)_app_irq_stack_end;

    for (int i = g_ctx_depth - 1; i >= 0; --i) {
        if (g_ctx_stack[i].type == CTX_APP_IRQ) {
            base_sp = g_ctx_stack[i].psp;  // stack grows downwards
            break;
        }
    }

    uint32_t sp = base_sp - 8u * sizeof(uint32_t);
    uint32_t *frame = (uint32_t *)sp;

    void (*user_handler)(void) = get_app_irq_handler(irqn, APP_CODE_START);

    frame[0] = (uint32_t)user_handler;
    frame[1] = 0;
    frame[2] = 0;
    frame[3] = 0;
    frame[4] = 0;
    frame[5] = 0;
    frame[6] = (uint32_t)&enter_app_irq_thread;
    frame[7] = 0x01000000u;

    next->psp = sp;

    uint32_t bp = convert_to_basepri(next->prio);
    set_BASEPRI(bp);

    __set_PSP(next->psp);
    __set_CONTROL(next->control);
    __ISB();

    return next->exc_return;
}

/**
 * Prepare everything to forward IRQ to app in unprivileged thread mode.
 * Saves interrupted context (given as input parameters) and builds a stack frame on irq stack.
 * @param interrupted_psp process stack pointer that was interrupted
 * @param interrupted_exc_ret LR register value / EXC_RETURN value
 */
uint32_t prepare_app_irq(uint32_t interrupted_psp, uint32_t interrupted_exc_ret)
{
    // Get exception number, convert to external IRQn = IPSR - 16
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    uint8_t irqn = (uint8_t)(ipsr - 16u);

    // Save interrupted context into current slot:
    fw_ctx_t *cur = &g_ctx_stack[g_ctx_depth];
    cur->psp        = interrupted_psp;
    cur->exc_return = interrupted_exc_ret;
    cur->control    = __get_CONTROL();

    // Let fw_start_app_irq() build a new context on the shared IRQ stack
    return build_app_irq_stack_frame(irqn);

    // When we return from this ISR, LR = new context's EXC_RETURN (0xFFFFFFFD),
    // PSP = new context's PSP, and execution resumes in Thread mode at app_irq_entry().
}

static const uint8_t g_forwarded_irqs[] = {
    // Example: external IRQ numbers (0..), not NVIC IRQn
    // (e.g. USART2_IRQn - 16, EXTI9_5_IRQn - 16, ...)
    EXTI15_10_IRQn,
};

static inline void fw_disable_forwarded_irqs(void)
{
    for (unsigned i = 0; i < sizeof(g_forwarded_irqs); ++i) {
        uint8_t irqn = g_forwarded_irqs[i];
        NVIC_DisableIRQ((IRQn_Type)(irqn + 16u));
        NVIC_ClearPendingIRQ((IRQn_Type)(irqn + 16u));
    }
}


/**
 * IRQ Handler that forwards interrupts to an unprivileged app handler in thread mode.
 * Sets BASEPRI such that lower or same interrupt priority sources cannot interrupt the current app handler,
 * as the app handler is running in thread mode.
 * Returns afterward into SVC Handler, which restores BASEPRI and returns into the original interrupted context.
 * Note: An malicious app may block return to SVC Handler. Make sure you've got a high-priority interrupt source
 * (like a tick) running that has higher priority than any interrupt to be serviced by the app. And check for
 * blocking behavior there.
 */
__attribute__((naked))
void Forwarded_IRQHandler(void)
{
    __asm volatile(
        // r0-r3 and r12 are backed up by the exception hardware, r4-r11 are
        // neither used by this asm nor clobbered by the called C code (calling
        // convention), so they stay live and reach the app handler context.
        // Only lr needs saving across the C call; r12 is pushed just for
        // 8-byte stack alignment.
        "push {r12, lr}        \n"
#if defined(MEASURE_INTERRUPT_DELEGATION_CYCLES)
        "ldr r0, =0xE0001004 \n" // r0 = DWT->CYCCNT address
        "ldr r1, [r0] \n" // r1 = DWT->CYCCNT value
        "ldr r0, =isr_cycles_start \n" // r0 = isr_cycles_start address
        "str r1, [r0] \n" // write r1 to isr_cycles_start
#endif
        "mrs   r0, psp         \n"  // r0 = PSP of interrupted context
        "mov   r1, lr          \n"  // r1 = EXC_RETURN
        "bl    prepare_app_irq \n"
        "cmp   r0, #0xFFFFFFFF \n" // check for return value == 0xFFFFFFFF (not valid)
        "beq   1f              \n"
        "mov   lr, r0          \n"
        "add   sp, sp, #8      \n" // discard saved r12 and original LR
        "bx    lr              \n"  // does not return to interrupted context, but into app irq thread handler
        "1: pop {r12, lr}      \n" // restore original LR
        "bx lr              \n" // uses original LR if returned LR == 0xFFFFFFFF
    );
}

extern UART_HandleTypeDef huart2;
extern volatile uint16_t full_frame_size;

/**
  * @brief This function handles USART2 global interrupt.
  */
__attribute__((naked))
void USART2_IRQHandler(void)
{
    __asm volatile(
        ".syntax unified                        \n"

        /* r0-r3 and r12 are backed up by the exception hardware, r4-r11 are
           neither used by this asm nor clobbered by the called C code (calling
           convention), so they stay live and reach the worker context.
           Only lr needs saving across the C calls; r12 is pushed just for
           8-byte stack alignment. */
        "push   {r12, lr}               \n"

        /* HAL_UART_IRQHandler(&huart2); */
        "ldr     r0, =huart2                    \n"
        "bl      HAL_UART_IRQHandler            \n" // do not measure this - this is not part of UART screening overhead

        /* Load full_frame_size (pending-frame flag) and check != 0 */
        "ldr     r12, =full_frame_size          \n" // r12 = &full_frame_size
        "ldr     r12, [r12]                     \n" // r12 = full_frame_size
        "cmp     r12, #0                        \n"
        "beq     1f                             \n" // no pending frame -> skip worker

#if defined(MEASURE_UART_SCREENING_CYCLES)
"ldr r0, =0xE0001004 \n" // r0 = DWT->CYCCNT address
"ldr r1, [r0] \n" // r1 = DWT->CYCCNT value
"ldr r0, =isr_cycles_start \n" // r0 = isr_cycles_start address
"str r1, [r0] \n" // write r1 to isr_cycles_start
#endif

        /* build_arot_worker_stack_frame(PSP, original_EXC_RETURN, &arot_uart_worker, NULL, full_frame_size);
           the worker ignores its arguments and reads its state (pending frame
           slot and assembly buffer) from uart_handler globals */
        "mrs     r0, psp                        \n" // r0 = PSP of interrupted context
        "ldr     r1, [sp, #4]                   \n" // r1 = saved original LR (EXC_RETURN)
        "ldr     r2, =arot_uart_worker          \n" // r2 = worker entry
        "movs    r3, #0                         \n" // r3 = 0 (data argument, unused by arot_uart_worker)
        "sub     sp, sp, #8                     \n" // outgoing argument area, keeps SP 8-byte aligned for the call
        "str     r12, [sp]                      \n" // 5th C argument (size = full_frame_size)
        "bl      build_arot_worker_stack_frame  \n" // r0 = new EXC_RETURN or 0xFFFFFFFF
        "add     sp, sp, #8                     \n" // discard 5th argument + padding

        "cmp     r0, #0xFFFFFFFF                \n" // special value = "do not start worker"
        "beq     1f                             \n"

        /* Use new EXC_RETURN from r0: the interrupted context's r4-r11 are
           still live in the registers and are handed to the worker, whose C
           code preserves them until its SVC return */
        "add     sp, sp, #8                     \n" // discard saved r12 and original LR
        "mov     lr, r0                         \n" // lr = new EXC_RETURN
        "bx      lr                             \n" // exception return into worker Thread context

        "1:                                      \n"
        /* No worker: restore original LR and return to interrupted context */
        "pop     {r12, lr}                      \n"
        "bx      lr                             \n"

        :
        :
        : "r0", "r1", "r2", "r3", "r12", "lr", "cc", "memory"
    );
}


uint32_t build_arot_worker_stack_frame(uint32_t interrupted_psp, uint32_t interrupted_exc_ret, void (*worker)(uint8_t* data, uint16_t size), uint8_t* data, uint16_t size)
{
    if (g_arot_uart_worker_running) {
        return 0xFFFFFFFF; // already running; optionally queue another event
    }
    if (g_ctx_depth >= MAX_NEST)
        while (1) { }

    // Get exception number, convert to external IRQn = IPSR - 16
    uint32_t ipsr;
    __asm volatile("mrs %0, ipsr" : "=r"(ipsr));
    uint8_t irqn = (uint8_t)(ipsr - 16u);

    fw_ctx_t *prev = &g_ctx_stack[g_ctx_depth];
    fw_ctx_t *next = &g_ctx_stack[++g_ctx_depth];

    g_arot_uart_worker_running = 1;

    // Save interrupted context (app main or app IRQ)
    prev->psp        = interrupted_psp;
    prev->exc_return = interrupted_exc_ret;
    prev->control    = __get_CONTROL();

    // Setup worker context
    next->type        = CTX_AROT_WORKER;
    next->irqn        = irqn;
    next->prio        = get_irq_preempt_prio(irqn);
    next->tick_budget = 0;
    next->tick_used   = 0;

    next->control     = (1u << 1);      // Thread mode, PSP, privileged (nPRIV=0)
    next->exc_return  = 0xFFFFFFFDu;

    uint32_t base_sp  = (uint32_t)_arot_worker_stack_end;
    uint32_t sp       = base_sp - 8u * sizeof(uint32_t);
    uint32_t *frame   = (uint32_t *)sp;

    frame[0] = (uint32_t) data;                 // R0
    frame[1] = size;
    frame[2] = 0;
    frame[3] = 0;
    frame[4] = 0;
    frame[5] = 0;
    frame[6] = (uint32_t)worker;  // PC
    frame[7] = 0x01000000u;       // xPSR

    next->psp = sp;

    uint32_t bp = convert_to_basepri(next->prio);
    set_BASEPRI(bp);
    HAL_NVIC_DisableIRQ(DMA1_Channel6_IRQn);

    __set_PSP(next->psp);
    __set_CONTROL(next->control);
    __ISB();

    return next->exc_return;
}



__attribute__((naked))
void SVC_Handler(void)
{
    __asm volatile(
        // r0-r3 and r12 are backed up by the exception hardware, r4-r11 are
        // neither used by this asm nor clobbered by the called C code (calling
        // convention), so they stay live and reach the resumed context.
        // Only lr needs saving across the C calls; r12 is pushed just for
        // 8-byte stack alignment.
        "push {r12, lr} \n"
#if defined(MEASURE_SERVICE_CALL_CYCLES)
        "ldr r0, =isr_cycles_start \n" // r0 = isr_cycles_start address
        "ldr r1, [r0] \n"
        "cmp r1, #0 \n"
        "bne  6f \n" //skip writing start if already valid (means we are in the second entry into this handler)
        "ldr r1, =0xE0001004 \n" // r0 = DWT->CYCCNT address
        "ldr r1, [r1] \n" // r1 = DWT->CYCCNT value
        "str r1, [r0] \n" // write r1 to isr_cycles_start
#endif
        "6: tst   lr, #4           \n"
        "ite   eq               \n"
        "mrseq r0, msp          \n" // r0 = stacked frame ptr
        "mrsne r0, psp          \n"
        "ldr   r1, [r0, #24]    \n"  // stacked PC
        "subs  r1, r1, #2       \n"  // SVC insn address
        "ldrb  r2, [r1]         \n"  // SVC immediate

        "cmp   r2, %0           \n" // SVC_APP_IRQ_RETURN?
        "beq   2f               \n"
        "cmp   r2, %1           \n" // SVC_BOOT_WORK_DONE?
        "beq   3f               \n"
        "cmp   r2, %2           \n" // SVC_WRITE_USART2?
        "beq   4f               \n"
        "b     1f               \n"

        "2: mov r0, #0          \n"
        "bl   unstack_app_irq   \n"

#if defined(MEASURE_INTERRUPT_DELEGATION_CYCLES)
        // write cycles count
        "push {r0} \n"
        "ldr r0, =0xE0001004 \n"
        "ldr r0, [r0] \n" // r0 = end
        "ldr r1, =isr_cycles_start \n"
        "ldr r1, [r1] \n" // r1 = start
        "subs r0, r0, r1 \n" // r0 = total cycles
        "ldr r2, =isr_cycles_array \n" // r2 = p measurement array
        "ldr r3, =isr_cycles_offset \n"
        "ldr r3, [r3] \n" // r3 = offset
        "add r2, r2, r3 \n" // r2 = p measurement array + offset
        "str r0, [r2] \n" // store (end - start) at r2
        "ldr r1, =isr_cycles_task_start \n"
        "ldr r1, [r1] \n" // r1 = pause start
        "ldr r0, =isr_cycles_task_end \n"
        "ldr r0, [r0] \n" // r0 = pause end
        "subs r0, r0, r1 \n" // r0 = pause cycles
        "str r0, [r2, #4] \n" // store pause cycles at r2 + 4
        "add r3, r3, #8 \n" // increment offset
        "ldr r2, =isr_cycles_offset \n" // r2 = p offset
        "str r3, [r2] \n"
        "pop {r0} \n"
#endif

        "b    5f                     \n"

        "3: bl   unstack_arot_worker \n" // r0 contains pointer to stacked frame
#if defined(MEASURE_UART_SCREENING_CYCLES) || defined(MEASURE_SERVICE_CALL_CYCLES)
        // write cycles count
        "push {r0} \n"
        "ldr r0, =0xE0001004 \n"
        "ldr r0, [r0] \n" // r0 = end
        "ldr r1, =isr_cycles_start \n"
        "ldr r1, [r1] \n" // r1 = start
        "subs r0, r0, r1 \n" // r0 = total cycles
        "ldr r2, =isr_cycles_array \n" // r2 = p measurement array
        "ldr r3, =isr_cycles_offset \n"
        "ldr r3, [r3] \n" // r3 = offset
        "add r2, r2, r3 \n" // r2 = p measurement array + offset
        "str r0, [r2] \n" // store (end - start) at r2
        "ldr r1, =isr_cycles_task_start \n"
        "ldr r1, [r1] \n" // r1 = pause start
        "ldr r0, =isr_cycles_task_end \n"
        "ldr r0, [r0] \n" // r0 = pause end
        "subs r0, r0, r1 \n" // r0 = pause cycles
        "str r0, [r2, #4] \n" // store pause cycles at r2 + 4
        "add r3, r3, #8 \n" // increment offset
        "ldr r2, =isr_cycles_offset \n" // r2 = p offset
        "str r3, [r2] \n"
        "ldr r1, =isr_cycles_start \n"
        "mov r0, #0 \n"
        "str r0, [r1] \n"
        "pop {r0} \n"
#endif
        "b    5f                       \n"

        /* build_arot_worker_stack_frame(PSP, original_EXC_RETURN, &send_usart2, data, size); */
        "4: ldr  r3, [r0]                   \n" // r3 = data
        "ldr  r12, [r0, #4]                 \n" // r12 = size
        "sub  sp, sp, #8                    \n" // outgoing argument area, keeps SP 8-byte aligned for the call
        "str  r12, [sp]                     \n" // 5th C argument (size)
        "mrs  r0, psp                       \n" // r0 = PSP of interrupted context
        "mov  r1, lr                        \n" // r1 = original EXC_RETURN
        "ldr  r2, =send_usart2              \n" // r2 = worker entry
        "bl   build_arot_worker_stack_frame \n" // r0 = new EXC_RETURN or 0xFFFFFFFF
        "add  sp, sp, #8                    \n" // discard 5th argument + padding

        "cmp  r0, #0xFFFFFFFF               \n" // special value = "do not start worker"
        "bne  5f                            \n"
        "pop  {r12, lr}                     \n" // not started: restore original LR
        "bx   lr                            \n" // return with original EXC_RETURN

        /* Resume another context (unstacked previous context or new worker):
           the interrupted context's r4-r11 are still live in the registers
           (untouched by this asm, preserved by the called C code), so the
           exception return resumes it with them intact. */
        "5: add  sp, sp, #8                 \n" // discard saved r12 and original LR
        "mov  lr, r0                        \n" // lr = EXC_RETURN of the context to resume
        "bx   lr                            \n" // exception return into that context

        "1: b    .                          \n"  // unknown SVC -> trap
        :
        : "I"(SVC_APP_IRQ_RETURN), "I"(SVC_AROT_WORK_DONE), "I" (SVC_WRITE_USART2)
        : "r0", "r1", "r2", "r3", "r12", "lr", "memory"
    );
}




/*
void send_usart2(uint32_t *stacked_regs) {
    uint32_t stacked_pc = stacked_regs[6];

    const uint8_t *data = (const uint8_t *)stacked_regs[0]; // r0
    uint16_t len         = (uint16_t)stacked_regs[1];       // r1

    if ((uint32_t) data < APP_RAM_START || (uint32_t) data + len >= APP_RAM_END || len > 128) {
        stacked_regs[0] = false;
        return;
    }

    uint8_t data_copy[128];
    memcpy(data_copy, data, len);

    bool ok = UART2_Write_Privileged_Blocking(data_copy, len);
    stacked_regs[0] = (uint32_t)ok;                         // return in r0
    return;
}*/

// You must implement this for each forwarded IRQ
static void clear_app_irq_peripheral_flag(uint8_t irqn)
{
    if (irqn == EXTI15_10_IRQn) {
        HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_13);
    }
}

uint32_t unstack_app_irq(bool aborted)
{
    fw_ctx_t *cur = &g_ctx_stack[g_ctx_depth];
    if (cur->type != CTX_APP_IRQ) {
        while (1) { }  // unexpected SVC
    }

    uint8_t irqn = cur->irqn;

#if defined(MEASURE_INTERRUPT_DELEGATION_CYCLES)
    isr_cycles_task_start = DWT->CYCCNT;
#endif
    // Clear peripheral + NVIC pending for this app IRQ
    clear_app_irq_peripheral_flag(irqn);
    NVIC_ClearPendingIRQ(irqn);
#if defined(MEASURE_INTERRUPT_DELEGATION_CYCLES)
    isr_cycles_task_end = DWT->CYCCNT;
#endif

    if (aborted) {
        // Optionally: record that this IRQ timed out.
    }

    // Pop to previous context
    if (g_ctx_depth == 0) while (1) { }
    g_ctx_depth--;
    fw_ctx_t *prev = &g_ctx_stack[g_ctx_depth];

    // Restore BASEPRI threshold
    if (prev->type == CTX_APP_IRQ) {
        uint32_t bp = convert_to_basepri(prev->prio);
        set_BASEPRI(bp);
    } else {
        set_BASEPRI(0);
    }

    // Restore PSP, CONTROL, LR
    __set_PSP(prev->psp);
    __set_CONTROL(prev->control);
    __ISB();
    return prev->exc_return;
}

uint32_t unstack_arot_worker(uint32_t *frame)
{
    fw_ctx_t *cur = &g_ctx_stack[g_ctx_depth];
    if (cur->type != CTX_AROT_WORKER) {
        while (1) { }  // unexpected
    }

    g_arot_uart_worker_running = 0;

    if (get_update_in_progress()) {
        // --- UPDATE MODE: do NOT return to app; go to idle in Thread mode ---

        // 1) Stop app-related IRQ forwarding
        fw_disable_forwarded_irqs();

        // 2) Reset context stack to a single boot-main context
        uint32_t psp     = __get_PSP();     // current worker PSP
        uint32_t control = __get_CONTROL(); // privileged Thread+PSP

        g_ctx_depth = 0;
        fw_ctx_t *boot = &g_ctx_stack[0];

        boot->psp         = psp;
        boot->exc_return  = 0xFFFFFFFDu;    // not really used now, but kept consistent
        boot->control     = (1u << 1);      // Thread mode, PSP, privileged (nPRIV=0)
        boot->type        = CTX_BOOT_MAIN;
        boot->irqn        = IRQ_NONE;
        boot->prio        = 0;
        boot->tick_budget = 0;
        boot->tick_used   = 0;

        // 3) Allow all interrupts (or apply bootloader policy)
        set_BASEPRI(0);
        HAL_NVIC_EnableIRQ(DMA1_Channel6_IRQn);

        // 4) Ensure Thread mode will be privileged + PSP on exception return
        __set_CONTROL(boot->control);
        __ISB();

        // 5) Patch the stacked frame:
        // frame layout: [0]=R0, [1]=R1, [2]=R2, [3]=R3, [4]=R12, [5]=LR, [6]=PC, [7]=xPSR
        frame[0] = 0;
        frame[1] = 0;
        frame[2] = 0;
        frame[3] = 0;
        frame[4] = 0;
        frame[5] = 0;                            // LR in Thread (optional)
        if (full_frame_size != 0) {
            // A frame was completed while this worker was finishing: run the
            // worker again so it is processed now instead of being left
            // pending until the next interrupt (there may not be one).
            frame[6] = (uint32_t)&arot_uart_worker;
        } else {
            frame[6] = (uint32_t)&update_idle_loop;      // PC: start executing fw_idle_loop
        }
        frame[7] |= 0x01000000u;                 // ensure T-bit set

        return 0xFFFFFFFDu;
    } else {
        if (g_ctx_depth == 0) while (1) { }
        g_ctx_depth--;
        fw_ctx_t *prev = &g_ctx_stack[g_ctx_depth];

        // Restore BASEPRI: only app IRQ contexts need masking
        if (prev->type == CTX_APP_IRQ) {
            uint32_t bp = convert_to_basepri(prev->prio);
            set_BASEPRI(bp);
        } else {
            set_BASEPRI(0);
        }
        HAL_NVIC_EnableIRQ(DMA1_Channel6_IRQn);

        __set_PSP(prev->psp);
        __set_CONTROL(prev->control);
        __ISB();
        return prev->exc_return;
    }

}

// 50 ticks = ~1 second
uint32_t* shared_tick = (uint32_t*) ACTIVE_ROT_RAM_CODE_END - 4;

/**
  * This handler extends the
  */
void SysTick_Handler_with_AppIRQTimeout(void)
{
#if defined(MEASURE_TICK_CYCLES)
    isr_cycles_start = DWT->CYCCNT;
#endif

    HAL_IncTick();
    uint32_t current_tick = HAL_GetTick();
    *shared_tick = current_tick;

    fw_ctx_t *cur = &g_ctx_stack[g_ctx_depth];

    // Only time app IRQ contexts
    if (cur->type == CTX_APP_IRQ && cur->tick_budget != 0) {
        cur->tick_used++;
        if (cur->tick_used >= cur->tick_budget) {
            unstack_app_irq(true);
#ifndef MEASURE_TICK_CYCLES
            uart_transmit_cobs_string("App IRQ timeouted\n");
#endif
            // After this, exception return from SysTick will resume the previous context
            // (outer app IRQ or main thread), not the aborted handler.
        }
    }
#if defined(MEASURE_TICK_CYCLES)
    isr_cycles_end = DWT->CYCCNT;
    isr_cycles_array[isr_cycles_offset/8].setup_cycles = isr_cycles_end - isr_cycles_start;
    if (isr_cycles_offset < 800) {
        isr_cycles_offset += 8;
    }
#endif
}

