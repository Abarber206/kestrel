/* Kestrel OS - processes and the scheduler
 *
 * Process 0 is the kernel itself: the desktop's event loop. User programs
 * are ELF files loaded from the disk into their own address space and run
 * in ring 3.
 *
 * Scheduling rules (one CPU, no locks needed):
 *   - kernel code is never preempted; it only gives up the CPU on purpose
 *     (the desktop when it's idle, a system call when it has to wait)
 *   - a user program is preempted by the timer every 10 ms
 *   - after any user program runs, the desktop runs next, so the mouse and
 *     windows stay smooth; user programs share the rest round-robin
 */
#include "kernel.h"

#define KSTACK_SIZE (16 * 1024)
#define USTACK_PAGES 16                  /* mapped when a program starts */
#define USTACK_TOP  0xBFFFF000u
#define USTACK_MAX  (4u << 20)            /* the stack grows on demand up to 4 MB */

struct proc procs[MAXPROC];
struct proc *current;
static int next_pid = 1, last_user;

extern void task_switch(uint32_t *old_esp, uint32_t new_esp);
extern void user_enter(void);

void sched_init(void)
{
    memset(procs, 0, sizeof procs);
    procs[0].pid = 0;
    procs[0].state = P_RUNNING;
    procs[0].pagedir = vmm_kernel_space();
    strcpy(procs[0].name, "kestrel");
    current = &procs[0];
}

struct proc *proc_by_pid(int pid)
{
    for (int i = 1; i < MAXPROC; i++)
        if (procs[i].pid == pid && procs[i].state != P_FREE && procs[i].state != P_ZOMBIE)
            return &procs[i];
    return NULL;
}

static bool runnable(struct proc *p, uint32_t now)
{
    if (p->state == P_READY)
        return true;
    if (p->state == P_BLOCKED && p->wake_ms && (int32_t)(now - p->wake_ms) >= 0) {
        p->state = P_READY;
        p->wait = W_NONE;
        p->wake_ms = 0;
        return true;
    }
    return false;
}

bool sched_user_ready(void)
{
    uint32_t now = timer_ms();
    for (int i = 1; i < MAXPROC; i++)
        if (runnable(&procs[i], now))
            return true;
    return false;
}

/* pick the next task and switch to it; call with interrupts off */
void schedule(void)
{
    struct proc *prev = current, *next = NULL;
    uint32_t now = timer_ms();

    if (prev != &procs[0] && procs[0].state != P_FREE) {
        next = &procs[0];                       /* the desktop runs after any user program */
    } else {
        for (int k = 1; k <= MAXPROC - 1; k++) {
            struct proc *p = &procs[1 + (last_user + k - 1) % (MAXPROC - 1)];
            if (runnable(p, now)) { next = p; break; }
        }
        if (!next)
            next = prev->state == P_RUNNING ? prev : &procs[0];
    }
    if (next == prev)
        return;
    if (prev->state == P_RUNNING)
        prev->state = P_READY;
    next->state = P_RUNNING;
    if (next != &procs[0])
        last_user = (int)(next - procs);
    if (prev != &procs[0])
        fpu_save(prev->fpu);                    /* the desktop never uses the FPU */
    if (next != &procs[0])
        fpu_restore(next->fpu);
    current = next;
    tss_set_kernel_stack(next->kstack ? (uint32_t)next->kstack + KSTACK_SIZE : 0);
    vmm_switch(next->pagedir);
    task_switch(&prev->esp, next->esp);
}

/* the desktop calls this when it has a moment: run programs, or sleep */
void sched_idle(bool busy)
{
    uint32_t f = irq_save();
    if (sched_user_ready())
        schedule();
    else if (!busy)
        __asm__ volatile ("sti; hlt" ::: "memory");
    irq_restore(f);
}

/* timer tick: preempt the program that was running in user mode */
void sched_tick(struct regs *r)
{
    if ((r->cs & 3) == 3 && current != &procs[0]) {
        current->cpu_ticks++;
        schedule();
    }
}

void proc_block(int wait, uint32_t timeout_ms)
{
    current->state = P_BLOCKED;
    current->wait = wait;
    current->wake_ms = timeout_ms ? timer_ms() + timeout_ms : 0;
    if (timeout_ms && !current->wake_ms) current->wake_ms = 1;
    schedule();
}

void proc_wake(struct proc *p)
{
    if (p && p->state == P_BLOCKED) {
        p->state = P_READY;
        p->wait = W_NONE;
        p->wake_ms = 0;
    }
}

/* ------------------------------------------------------------------ */
/* loading programs                                                    */
/* ------------------------------------------------------------------ */
struct elf_header {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} __attribute__((packed));

struct elf_phdr {
    uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
} __attribute__((packed));

/* copy into another address space through the identity map */
static bool copy_out(uint32_t pd, uint32_t dst, const void *src, uint32_t len)
{
    const uint8_t *s = src;
    while (len) {
        uint32_t phys = vmm_lookup(pd, dst);
        if (!phys)
            return false;
        uint32_t n = PAGE_SIZE - (dst & 0xFFF);
        if (n > len) n = len;
        memcpy((void *)phys, s, n);
        dst += n; s += n; len -= n;
    }
    return true;
}

static bool map_range(uint32_t pd, uint32_t start, uint32_t end)
{
    for (uint32_t a = start & ~0xFFFu; a < end; a += PAGE_SIZE) {
        if (vmm_lookup(pd, a))
            continue;
        uint32_t frame = pmm_alloc();
        if (!frame)
            return false;
        memset((void *)frame, 0, PAGE_SIZE);
        if (!vmm_map_user(pd, a, frame)) {
            pmm_free(frame);
            return false;
        }
    }
    return true;
}

static const char *load_elf(uint32_t pd, const uint8_t *img, uint32_t size, uint32_t *entry, uint32_t *brk)
{
    const struct elf_header *h = (const void *)img;
    if (size < sizeof *h || memcmp(h->ident, "\x7f" "ELF", 4))
        return "not a program (no ELF header)";
    if (h->ident[4] != 1 || h->ident[5] != 1 || h->machine != 3 || h->type != 2)
        return "not a 32-bit x86 program";
    if (h->phentsize != sizeof(struct elf_phdr) || h->phoff + h->phnum * sizeof(struct elf_phdr) > size)
        return "damaged program header";
    uint32_t top = USER_BASE;
    for (int i = 0; i < h->phnum; i++) {
        const struct elf_phdr *ph = (const void *)(img + h->phoff + i * sizeof(struct elf_phdr));
        if (ph->type != 1 || ph->memsz == 0)
            continue;
        if (ph->vaddr < USER_BASE || ph->vaddr + ph->memsz > USTACK_TOP - USTACK_MAX - PAGE_SIZE ||
            ph->vaddr + ph->memsz < ph->vaddr || ph->filesz > ph->memsz || ph->offset + ph->filesz > size)
            return "program wants memory outside its space";
        if (!map_range(pd, ph->vaddr, ph->vaddr + ph->memsz))
            return "out of memory";
        if (!copy_out(pd, ph->vaddr, img + ph->offset, ph->filesz))
            return "out of memory";
        if (ph->vaddr + ph->memsz > top)
            top = ph->vaddr + ph->memsz;
    }
    if (h->entry < USER_BASE || h->entry >= top)
        return "bad entry point";
    *entry = h->entry;
    *brk = (top + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    return NULL;
}

/* A program touched an unmapped page just below its stack: give it a fresh page,
 * so deep recursion (a JavaScript engine, say) works without reserving 4 MB up front. */
bool proc_grow_stack(uint32_t addr)
{
    if (!current || current == &procs[0] || !current->pagedir || addr >= USTACK_TOP || addr < USTACK_TOP - USTACK_MAX)
        return false;
    uint32_t pg = addr & ~(PAGE_SIZE - 1);
    if (vmm_lookup(current->pagedir, pg))
        return false;
    uint32_t f = pmm_alloc();
    if (!f) return false;
    memset((void *)f, 0, PAGE_SIZE);
    if (!vmm_map_user(current->pagedir, pg, f)) { pmm_free(f); return false; }
    return true;
}

int proc_spawn(const char *path, int argc, char **argv, term_t *term, const char **why)
{
    static char reason[96];
    *why = reason;
    int slot = 0;
    for (int i = 1; i < MAXPROC; i++)
        if (procs[i].state == P_FREE) { slot = i; break; }
    if (!slot) { strcpy(reason, "too many programs running"); return -1; }

    void *img;
    uint32_t size;
    int r = fs_read(path, &img, &size);
    if (r) { ksnprintf(reason, sizeof reason, "%s", fs_strerror(r)); return -1; }

    uint32_t pd = vmm_new_space();
    uint8_t *kstack = kmalloc(KSTACK_SIZE);
    uint32_t entry = 0, brk = 0;
    const char *err = (!pd || !kstack) ? "out of memory" : load_elf(pd, img, size, &entry, &brk);
    kfree(img);
    if (!err && !map_range(pd, USTACK_TOP - USTACK_PAGES * PAGE_SIZE, USTACK_TOP))
        err = "out of memory";

    /* argc/argv at the top of the user stack: [argc][argv0..argvN-1][0][strings] */
    uint32_t sp = USTACK_TOP;
    uint32_t uargv[16];
    if (argc > 15) argc = 15;
    for (int i = argc - 1; !err && i >= 0; i--) {
        uint32_t len = (uint32_t)strlen(argv[i]) + 1;
        sp -= len;
        if (!copy_out(pd, sp, argv[i], len)) err = "out of memory";
        uargv[i] = sp;
    }
    uargv[argc] = 0;
    sp &= ~15u;
    sp -= (uint32_t)(argc + 1) * 4;
    if (!err && !copy_out(pd, sp, uargv, (uint32_t)(argc + 1) * 4)) err = "out of memory";
    sp -= 4;
    uint32_t ac = (uint32_t)argc;
    if (!err && !copy_out(pd, sp, &ac, 4)) err = "out of memory";

    if (err) {
        if (pd) vmm_free_space(pd);
        kfree(kstack);
        strcpy(reason, err);
        return -1;
    }

    struct proc *p = &procs[slot];
    memset(p, 0, sizeof *p);
    p->pid = next_pid++;
    p->pagedir = pd;
    p->kstack = kstack;
    p->brk = p->brk_base = brk;
    p->term = term;
    fpu_reset_state(p->fpu);
    const char *base = path;
    for (const char *q = path; *q; q++) if (*q == '/') base = q + 1;
    strncpy(p->name, base, sizeof p->name - 1);
    char *dot = strchr(p->name, '.');
    if (dot) *dot = 0;

    /* first switch lands in user_enter, which irets to the program */
    uint32_t *k = (uint32_t *)(kstack + KSTACK_SIZE);
    *--k = 0x23;                  /* ss */
    *--k = sp;                    /* esp */
    *--k = 0x202;                 /* eflags: interrupts on */
    *--k = 0x1B;                  /* cs */
    *--k = entry;                 /* eip */
    *--k = (uint32_t)user_enter;  /* task_switch's return address */
    *--k = 0; *--k = 0; *--k = 0; *--k = 0;   /* ebp ebx esi edi */
    p->esp = (uint32_t)k;
    p->state = P_READY;
    klog("proc: started %s (pid %d), entry %x\n", p->name, p->pid, entry);
    return p->pid;
}

/* ------------------------------------------------------------------ */
/* ending programs                                                     */
/* ------------------------------------------------------------------ */
void proc_exit(int code, const char *msg)
{
    current->exit_code = code;
    if (msg) strncpy(current->exit_msg, msg, sizeof current->exit_msg - 1);
    current->state = P_ZOMBIE;
    schedule();                   /* never comes back */
    for (;;) hlt();
}

void proc_kill(struct proc *p, const char *msg)
{
    if (!p || p == current || p->state == P_FREE || p->state == P_ZOMBIE)
        return;
    p->exit_code = -1;
    strncpy(p->exit_msg, msg, sizeof p->exit_msg - 1);
    p->state = P_ZOMBIE;
}

/* a terminal is going away: detach every program that writes to it */
void proc_term_closed(term_t *t)
{
    for (int i = 1; i < MAXPROC; i++) {
        struct proc *p = &procs[i];
        if (p->state == P_FREE || p->term != t)
            continue;
        p->term = NULL;
        if (t->fg_pid == p->pid)
            proc_kill(p, "its terminal was closed");
    }
}

/* the desktop frees finished programs (never the one running) */
void proc_reap(void)
{
    for (int i = 1; i < MAXPROC; i++) {
        struct proc *p = &procs[i];
        if (p->state != P_ZOMBIE)
            continue;
        for (int k = 0; k < 8; k++) {
            window_t *w = p->wins[k] ? wm_find(p->wins[k]) : NULL;
            if (w) {
                w->app = NULL;                     /* no events for a dead owner */
                wm_close(w);
            }
        }
        term_t *t = p->term;
        if (t && !t->win->closing) {
            uint32_t fg = t->fg;
            if (p->exit_msg[0]) {
                t->fg = 0xFF7A6B;
                term_write(t, "\n");
                term_write(t, p->exit_msg);
                term_write(t, "\n");
            }
            if (t->fg_pid == p->pid) {
                t->fg_pid = 0;
                if (t->has_shell) {
                    t->fg = fg;
                    shell_prompt(t);
                } else {
                    char m[64];
                    t->fg = 0x8A939C;
                    ksnprintf(m, sizeof m, "\n[%s finished]\n", p->name);
                    term_write(t, m);
                }
            }
            t->fg = fg;
        }
        klog("proc: %s (pid %d) ended, code %d\n", p->name, p->pid, p->exit_code);
        vmm_free_space(p->pagedir);
        kfree(p->kstack);
        memset(p, 0, sizeof *p);
    }
}

/* ------------------------------------------------------------------ */
/* keyboard input for a program running in a terminal                  */
/* ------------------------------------------------------------------ */
void proc_stdin_key(term_t *t, int k)
{
    struct proc *p = proc_by_pid(t->fg_pid);
    if (!p) {
        t->fg_pid = 0;
        return;
    }
    if (k == 3) {                                  /* Ctrl+C */
        term_write(t, "^C");
        proc_kill(p, "[stopped with Ctrl+C]");
        return;
    }
    if (p->inready)
        return;                                    /* a line is already waiting */
    if (k == '\n') {
        p->inbuf[p->inlen++] = '\n';
        p->inready = true;
        term_putc(t, '\n');
        term_flush(t);
        if (p->wait == W_STDIN)
            proc_wake(p);
    } else if (k == '\b') {
        if (p->inlen > 0) {
            p->inlen--;
            term_putc(t, '\b');
            term_flush(t);
        }
    } else if (k >= 32 && k < 127 && p->inlen < (int)sizeof p->inbuf - 2) {
        p->inbuf[p->inlen++] = (char)k;
        term_putc(t, (char)k);
        term_flush(t);
    }
}

void proc_push_event(struct proc *p, const struct uevent *ev)
{
    if (!p)
        return;
    int last = (p->evhead + EVQ - 1) % EVQ;
    if (ev->type == EV_MOUSE_MOVE && p->evhead != p->evtail && p->evq[last].type == EV_MOUSE_MOVE) {
        p->evq[last] = *ev;                        /* merge mouse moves */
    } else {
        int n = (p->evhead + 1) % EVQ;
        if (n == p->evtail)
            return;                                /* queue full: drop */
        p->evq[p->evhead] = *ev;
        p->evhead = n;
    }
    if (p->wait == W_EVENT)
        proc_wake(p);
}
