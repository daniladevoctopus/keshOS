/**
 * 
 * @file : /src/libk/core/syscall.c
 * @brief : Syscall dispatcher.
 * 
 * This file is a part of the Zen (ZenOS)
 * Operating System, and is released under
 * the terms of the MIT Licensing : Read
 * LICENSE at the root of the repository.
 * 
 * @copyright (c) 2026
 * @author : Rishies2010
 * 
 */

#include "../../../userland/include/keshos_version.h"
#include "syscall.h"
#include "elf.h"
#include "../debug/log.h"
#include "../../drv/net/net.h"
#include "../../drv/keyboard.h"
#include "../../drv/keyboard.h"
#include "../../drv/mouse.h"
#include "../../drv/speaker.h"
#include "../../drv/vga.h"
#include "../../drv/disk/fat.h"
#include "../../drv/disk/vfs.h"
#include "../../drv/disk/devfs.h"
#include "../../drv/audio/audio.h"
#include "../../drv/disk/block.h"
#include "../../drv/usb/usb.h"
#include "../../drv/net/pci.h"
#include "../../../userland/include/hardware_info.h"
#include "entropy.h"
#include "fd.h"
#include "../../kernel/signal.h"
#include "../../kernel/sched.h"
#include "../../drv/hpet.h"
#include "../../drv/rtc.h"
#include "../../cpu/uACPI/acpi.h"
#include "../../cpu/gdt.h"
#include "../../cpu/smp.h"
#include "../string.h"
#include "mem.h"
#include "socket.h"
#include "harp_session.h"
#include "unix_sock.h"

extern void syscall_entry(void);

#define SHM_VIRT_BASE 0x0000500000000000ULL
#define FB_VIRT_BASE 0x0000600000000000ULL
#define USER_MMAP_START 0x0000200000000000ULL
#define USER_MMAP_END SHM_VIRT_BASE

#define ZEN_PR_SET_NAME 15
#define ZEN_PR_GET_NAME 16
#define ZEN_PR_CAPBSET_READ 23
#define ZEN_PR_CAPBSET_DROP 24
#define ZEN_PR_SET_NO_NEW_PRIVS 38
#define ZEN_PR_GET_NO_NEW_PRIVS 39
#define ZEN_PR_CAP_AMBIENT 47

typedef struct
{
    char name[SHM_NAME_MAX];
    uint64_t phys;
    size_t pages;
    uint32_t refs;
    bool in_use;
} shm_region_t;

static shm_region_t shm_table[SHM_MAX];

#define MSR_EFER 0xC0000080
#define MSR_STAR 0xC0000081
#define MSR_LSTAR 0xC0000082
#define MSR_FMASK 0xC0000084
#define MSR_FS_BASE 0xC0000100
#define MSR_KERNEL_GS_BASE 0xC0000101
#define MSR_GS_BASE 0xC0000102

#define UNIX_AF_LOCAL 1
#define UNIX_SOCK_STREAM 1
#define UNIX_SOCK_DGRAM 2
#define UNIX_SOCK_NONBLOCK 04000
#define UNIX_SOCK_CLOEXEC 02000000

#define ZEN_POLLIN 0x0001
#define ZEN_POLLOUT 0x0004
#define ZEN_POLLERR 0x0008
#define ZEN_POLLHUP 0x0010
#define ZEN_POLLNVAL 0x0020

typedef struct
{
    uint16_t family;
    char path[108];
} sa_un_t;

typedef struct
{
    int fd;
    int16_t events;
    int16_t revents;
} pollfd_t;

static inline void write_msr64(uint32_t msr, uint64_t value)
{
    __asm__ volatile("wrmsr" : : "c"(msr), "a"((uint32_t)value), "d"((uint32_t)(value >> 32)));
}

void syscall_retain_special_user_mappings(page_table_t *pml4)
{
    if (!pml4)
        return;

    for (int i = 0; i < SHM_MAX; i++)
    {
        if (!shm_table[i].in_use)
            continue;
        uint64_t virt = SHM_VIRT_BASE + (uint64_t)i * 0x10000000ULL;
        if (virt_to_phys(pml4, virt) == shm_table[i].phys)
            shm_table[i].refs++;
    }
}

void syscall_release_special_user_mappings(page_table_t *pml4)
{
    if (!pml4)
        return;

    for (int i = 0; i < SHM_MAX; i++)
    {
        if (!shm_table[i].in_use)
            continue;
        uint64_t virt = SHM_VIRT_BASE + (uint64_t)i * 0x10000000ULL;
        if (virt_to_phys(pml4, virt) != shm_table[i].phys)
            continue;
        if (shm_table[i].refs > 0)
            shm_table[i].refs--;
        if (shm_table[i].refs == 0)
        {
            free_pages(shm_table[i].phys, shm_table[i].pages);
            memset(&shm_table[i], 0, sizeof(shm_table[i]));
        }
    }
}

static int unix_sock_copy_user_path(task_t *task, const sa_un_t *addr, char *out, size_t out_len)
{
    if (!task || !addr || !out || out_len == 0)
        return -22;

    if (addr->family != UNIX_AF_LOCAL)
        return -22;

    if (addr->path[0] == '/')
    {
        strncpy(out, addr->path, out_len - 1);
        out[out_len - 1] = '\0';
        return 0;
    }

    if (strcmp(task->cwd, "/") != 0)
        return -22;

    out[0] = '/';
    strncpy(out + 1, addr->path, out_len - 2);
    out[out_len - 1] = '\0';
    return 0;
}

static uint64_t user_page_flags_from_prot(int prot)
{
    uint64_t flags = PAGE_PRESENT;
    if (prot != 0)
        flags |= PAGE_USER;
    if (prot & 0x2)
        flags |= PAGE_WRITABLE;
    return flags;
}

static int user_range_is_free(page_table_t *pml4, uint64_t start, size_t pages)
{
    if (!pml4)
        return 0;

    for (size_t i = 0; i < pages; i++)
    {
        if (virt_to_phys(pml4, start + i * PAGE_SIZE))
            return 0;
    }

    return 1;
}

static void user_unmap_range(task_t *task, uint64_t start, size_t pages)
{
    if (!task || !task->pml4)
        return;

    for (size_t i = 0; i < pages; i++)
    {
        uint64_t virt = start + i * PAGE_SIZE;
        uint64_t phys = virt_to_phys(task->pml4, virt);
        if (phys)
        {
            unmap_page(task->pml4, virt);
            free_page(phys);
        }
    }
}

static uint64_t user_find_mmap_range(task_t *task, uint64_t hint, size_t pages)
{
    if (!task || !task->pml4 || !pages)
        return 0;

    uint64_t size = (uint64_t)pages * PAGE_SIZE;
    uint64_t start = hint ? (hint & ~(uint64_t)(PAGE_SIZE - 1)) : task_vm_owner(task)->mmap_base;
    if (start < USER_MMAP_START || start >= USER_MMAP_END)
        start = USER_MMAP_START;

    for (uint64_t base = start; base + size <= USER_MMAP_END; base += PAGE_SIZE)
    {
        if (user_range_is_free(task->pml4, base, pages))
            return base;
    }

    for (uint64_t base = USER_MMAP_START; base + size <= start; base += PAGE_SIZE)
    {
        if (user_range_is_free(task->pml4, base, pages))
            return base;
    }

    return 0;
}

static int write_user_u64(task_t *task, uint64_t uaddr, uint64_t value)
{
    if (!task || !task->pml4)
        return -14;

    uint64_t page0 = uaddr & ~(uint64_t)(PAGE_SIZE - 1);
    uint64_t off0 = uaddr & (PAGE_SIZE - 1);
    uint64_t phys0 = virt_to_phys(task->pml4, page0);
    if (!phys0)
        return -14;

    uint8_t bytes[sizeof(uint64_t)];
    memcpy(bytes, &value, sizeof(uint64_t));

    uint8_t *dst0 = (uint8_t *)(phys0 + KERNEL_VIRT_OFFSET + off0);
    size_t first = PAGE_SIZE - off0;
    if (first >= sizeof(uint64_t))
    {
        memcpy(dst0, bytes, sizeof(uint64_t));
        return 0;
    }

    memcpy(dst0, bytes, first);

    uint64_t page1 = page0 + PAGE_SIZE;
    uint64_t phys1 = virt_to_phys(task->pml4, page1);
    if (!phys1)
        return -14;

    uint8_t *dst1 = (uint8_t *)(phys1 + KERNEL_VIRT_OFFSET);
    memcpy(dst1, bytes + first, sizeof(uint64_t) - first);
    return 0;
}

static int map_user_page_checked(page_table_t *pml4, uint64_t virt, uint64_t phys, uint64_t flags)
{
    if (!pml4 || !phys)
        return -1;

    map_page(pml4, virt, phys, flags);
    if (virt_to_phys(pml4, virt) != phys)
        return -1;

    return 0;
}

static int poll_entry_once(task_t *task, pollfd_t *pfd)
{
    if (!pfd)
        return 0;

    pfd->revents = 0;
    if (pfd->fd < 0)
        return 0;

    if (pfd->fd < 3)
    {
        pfd->revents = pfd->events & (ZEN_POLLIN | ZEN_POLLOUT);
        return pfd->revents != 0;
    }

    if (!task || !task->fd_table || pfd->fd >= TASK_MAX_FDS ||
        !task->fd_table->entries[pfd->fd].used)
    {
        pfd->revents = ZEN_POLLNVAL;
        return 1;
    }

    fd_entry_t *e = &task->fd_table->entries[pfd->fd];
    switch (e->type)
    {
    case FD_FILE:
        pfd->revents = pfd->events & (ZEN_POLLIN | ZEN_POLLOUT);
        break;
    case FD_DIR:
        pfd->revents = pfd->events & ZEN_POLLIN;
        break;
    case FD_DEV:
    {
        int readable = 1;
        if (e->dev_ops && e->dev_ops->poll)
            readable = e->dev_ops->poll();
        pfd->revents = pfd->events & ZEN_POLLOUT;
        if (readable)
            pfd->revents |= pfd->events & ZEN_POLLIN;
        break;
    }
    case FD_STDIO:
        pfd->revents = pfd->events & (ZEN_POLLIN | ZEN_POLLOUT);
        break;
    case FD_PIPE_READ:
    {
        uint64_t flags = spinlock_acquire_irqsave(&e->pipe->lock);
        if ((pfd->events & ZEN_POLLIN) && (e->pipe->count > 0 || e->pipe->write_closed))
            pfd->revents |= ZEN_POLLIN;
        if (e->pipe->write_closed)
            pfd->revents |= ZEN_POLLHUP;
        spinlock_release_irqrestore(&e->pipe->lock, flags);
        break;
    }
    case FD_PIPE_WRITE:
    {
        uint64_t flags = spinlock_acquire_irqsave(&e->pipe->lock);
        if (e->pipe->read_closed)
            pfd->revents |= ZEN_POLLERR;
        else if ((pfd->events & ZEN_POLLOUT) && e->pipe->count < 4096)
            pfd->revents |= ZEN_POLLOUT;
        spinlock_release_irqrestore(&e->pipe->lock, flags);
        break;
    }
    case FD_PTY_MASTER:
    {
        uint64_t flags = spinlock_acquire_irqsave(&e->pty->lock);
        if ((pfd->events & ZEN_POLLIN) && e->pty->s2m_count > 0)
            pfd->revents |= ZEN_POLLIN;
        if ((pfd->events & ZEN_POLLOUT) && e->pty->slave_open)
            pfd->revents |= ZEN_POLLOUT;
        if (!e->pty->slave_open)
            pfd->revents |= ZEN_POLLHUP;
        spinlock_release_irqrestore(&e->pty->lock, flags);
        break;
    }
    case FD_PTY_SLAVE:
    {
        uint64_t flags = spinlock_acquire_irqsave(&e->pty->lock);
        if ((pfd->events & ZEN_POLLIN) && (e->pty->m2s_count > 0 || e->pty->eof_pending))
            pfd->revents |= ZEN_POLLIN;
        if ((pfd->events & ZEN_POLLOUT) && e->pty->master_open)
            pfd->revents |= ZEN_POLLOUT;
        if (!e->pty->master_open)
            pfd->revents |= ZEN_POLLHUP;
        spinlock_release_irqrestore(&e->pty->lock, flags);
        break;
    }
    case FD_UNIX_SOCK:
    {
        uint64_t flags = spinlock_acquire_irqsave(&e->usock->lock);
        if ((pfd->events & ZEN_POLLIN) && (e->usock->rcount > 0 || e->usock->read_closed))
            pfd->revents |= ZEN_POLLIN;
        if ((pfd->events & ZEN_POLLOUT) && e->usock->peer && !e->usock->peer->read_closed)
            pfd->revents |= ZEN_POLLOUT;
        if (e->usock->write_closed || e->usock->state == US_CLOSED)
            pfd->revents |= ZEN_POLLHUP;
        spinlock_release_irqrestore(&e->usock->lock, flags);
        break;
    }
    case FD_INET_SOCK:
    {
        uint32_t r = zsock_poll(e->isock);
        if ((pfd->events & ZEN_POLLIN) && (r & ZS_IN))
            pfd->revents |= ZEN_POLLIN;
        if ((pfd->events & ZEN_POLLOUT) && (r & ZS_OUT))
            pfd->revents |= ZEN_POLLOUT;
        if (r & ZS_ERR)
            pfd->revents |= ZEN_POLLERR;
        if (r & ZS_HUP)
            pfd->revents |= ZEN_POLLHUP;
        break;
    }
    default:
        pfd->revents = ZEN_POLLNVAL;
        break;
    }

    return pfd->revents != 0;
}

static zsock_t *inet_sock_from_fd(int fd)
{
    task_t *cur = sched_current_task();
    if (!cur || !cur->fd_table || fd < 0 || fd >= TASK_MAX_FDS)
        return NULL;
    fd_entry_t *e = &cur->fd_table->entries[fd];
    if (!e->used || e->type != FD_INET_SOCK)
        return NULL;
    return e->isock;
}

static int duplicate_fd(task_t *task, int oldfd, int minimum, int cloexec)
{
    if (!task || !task->fd_table || oldfd < 0 || oldfd >= TASK_MAX_FDS)
        return -9;
    if (minimum < 0 || minimum >= TASK_MAX_FDS)
        return -22;
    fd_entry_t *source = &task->fd_table->entries[oldfd];
    if (!source->used && (oldfd >= 3 || task->uid))
        return -9;
    int fd = fd_alloc_from(task->fd_table, minimum);
    if (fd < 0)
        return -24;
    fd_entry_t *destination = &task->fd_table->entries[fd];
    if (!source->used)
        *destination = (fd_entry_t){.type = FD_STDIO, .used = 1, .stdio_fd = oldfd};
    else if (fd_entry_clone(destination, source, 0) < 0)
        return -9;
    destination->cloexec = cloexec;
    return fd;
}

static int poll_fds_once(pollfd_t *fds, size_t count)
{
    task_t *task = sched_current_task();
    int ready = 0;
    for (size_t i = 0; i < count; i++)
        ready += poll_entry_once(task, &fds[i]);
    return ready;
}

void init_syscalls(void)
{
    uint64_t star = ((uint64_t)0x08 << 32) | ((uint64_t)0x13 << 48);
    write_msr64(MSR_STAR, star);

    uint64_t lstar = (uint64_t)&syscall_entry;
    write_msr64(MSR_LSTAR, lstar);

    uint64_t fmask = 0x200;
    write_msr64(MSR_FMASK, fmask);

    uint32_t efer_lo, efer_hi;
    __asm__ volatile("rdmsr" : "=a"(efer_lo), "=d"(efer_hi) : "c"(MSR_EFER));
    efer_lo |= 1;
    write_msr64(MSR_EFER, ((uint64_t)efer_hi << 32) | efer_lo);

    write_msr64(MSR_FS_BASE, 0);
    write_msr64(MSR_KERNEL_GS_BASE, 0);

    tss_t *cpu_tss = gdt_get_tss(smp_current_cpu_index());
    if (!cpu_tss)
        cpu_tss = gdt_get_tss(smp_bsp_cpu_index());

    uint64_t kernel_gs_base = (uint64_t)cpu_tss;
    write_msr64(MSR_GS_BASE, kernel_gs_base);

    log("Syscalls initialized.", 4, 0);
}

void syscall_prepare_user_return(uint64_t gs_base)
{
    task_t *current = sched_current_task();
    tss_t *cpu_tss = gdt_get_tss(smp_current_cpu_index());
    if (!cpu_tss)
        cpu_tss = gdt_get_tss(smp_bsp_cpu_index());

    write_msr64(MSR_FS_BASE, current ? current->user_fs_base : 0);
    write_msr64(MSR_KERNEL_GS_BASE, gs_base);

    uint64_t kernel_gs_base = (uint64_t)cpu_tss;
    write_msr64(MSR_GS_BASE, kernel_gs_base);
}

void syscall_prepare_sysret_return(uint64_t gs_base)
{
    task_t *current = sched_current_task();
    tss_t *cpu_tss = gdt_get_tss(smp_current_cpu_index());
    if (!cpu_tss)
        cpu_tss = gdt_get_tss(smp_bsp_cpu_index());

    write_msr64(MSR_FS_BASE, current ? current->user_fs_base : 0);
    uint64_t kernel_gs_base = (uint64_t)cpu_tss;
    write_msr64(MSR_KERNEL_GS_BASE, kernel_gs_base);
    write_msr64(MSR_GS_BASE, gs_base);
}

#define SIGFRAME_SIZE 64
static int account_user_buffer(task_t *task, uint64_t address, uint64_t size, int write);

static int user_range_mapped(task_t *task, uint64_t addr, uint64_t len)
{
    if (!task || !task->pml4 || len == 0)
        return 0;
    if (addr < USER_SPACE_START || addr + len < addr || addr + len > USER_SPACE_END)
        return 0;
    uint64_t first = addr & ~(uint64_t)(PAGE_SIZE - 1);
    uint64_t last = (addr + len - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    for (uint64_t v = first; v <= last; v += PAGE_SIZE)
    {
        if (!virt_to_phys(task->pml4, v))
            return 0;
    }
    return 1;
}

static void signal_deliver_on_return(task_t *task, uint64_t *frame, uint64_t *retval)
{
    if (!task || !frame || !task->sig_pending)
        return;

    for (int sig = 1; sig < NSIG; sig++)
    {
        if (!(task->sig_pending & (1ull << sig)))
            continue;
        if (task->sig_mask & (1ull << sig))
            continue;

        task->sig_pending &= ~(1ull << sig);
        zen_sigaction_t *sa = &task->sighandlers[sig];

        if (sa->handler == SIG_DFL || sa->handler == 0)
        {
            if (sig == SIGCHLD || sig == SIGCONT || sig == SIGURG || sig == SIGWINCH)
                continue;
            if (sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU)
            {
                sched_stop_current();
                continue;
            }
            task->exit_code = sig;
            task->state = TASK_DEAD;
            sched_yield();
            return;
        }

        if (sa->handler == SIG_IGN)
            continue;

        uint64_t user_rsp = frame[8];
        uint64_t S = ((user_rsp - 128 - SIGFRAME_SIZE) & ~(uint64_t)0xF) - 8;
        if (user_rsp >= USER_SPACE_END ||
            !(task->uid ? account_user_buffer(task, S, SIGFRAME_SIZE, 1) :
                          user_range_mapped(task, S, SIGFRAME_SIZE)))
        {
            task->exit_code = SIGSEGV;
            task->state = TASK_DEAD;
            sched_yield();
            return;
        }

        uint64_t *sf = (uint64_t *)S;
        uint8_t *tramp = (uint8_t *)(S + 48);
        sf[0] = S + 48;
        sf[1] = *retval;
        sf[2] = frame[7];
        sf[3] = frame[6];
        sf[4] = task->sig_mask;
        sf[5] = user_rsp;
        sf[7] = 0;
        tramp[0] = 0xB8;
        tramp[1] = (uint8_t)(SYSCALL_SIGRETURN & 0xFF);
        tramp[2] = (uint8_t)((SYSCALL_SIGRETURN >> 8) & 0xFF);
        tramp[3] = 0;
        tramp[4] = 0;
        tramp[5] = 0x0F;
        tramp[6] = 0x05;

        task->sig_mask |= sa->mask | (1ull << sig);
        frame[7] = sa->handler;
        frame[8] = S;
        frame[9] = (uint64_t)sig;
        return;
    }
}

#define ASYNC_SIG_MAGIC 0x5A4E53494741594EULL
#define ASYNC_REGS_OFF 64
#define ASYNC_FPU_OFF (ASYNC_REGS_OFF + ((sizeof(registers_t) + 63) & ~(size_t)63))
#define ASYNC_SIGFRAME_SIZE (ASYNC_FPU_OFF + 64 + FPU_STATE_AREA)
#define USER_CS_SEL 0x23
#define USER_SS_SEL 0x1B

extern void sig_return_iret(registers_t *regs) __attribute__((noreturn));

static void signal_kill_current(task_t *task, int code)
{
    task->exit_code = code;
    task->state = TASK_DEAD;
    sched_yield();
}

void signal_deliver_on_interrupt(registers_t *regs)
{
    if ((regs->cs & 3) != 3)
        return;
    task_t *task = sched_current_task();
    if (!task || task->is_kernel_task || task->is_idle_task)
        return;

    for (;;)
    {
        uint64_t avail = __atomic_load_n(&task->sig_pending, __ATOMIC_ACQUIRE) & ~task->sig_mask;
        if (!avail)
            return;

        int sig = 1;
        while (sig < NSIG && !(avail & (1ull << sig)))
            sig++;
        if (sig >= NSIG)
            return;

        __atomic_fetch_and(&task->sig_pending, ~(1ull << sig), __ATOMIC_ACQ_REL);
        zen_sigaction_t *sa = &task->sighandlers[sig];

        if (sa->handler == SIG_DFL || sa->handler == 0)
        {
            if (sig == SIGCHLD || sig == SIGCONT || sig == SIGURG || sig == SIGWINCH)
                continue;
            if (sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU)
            {
                sched_stop_current();
                continue;
            }
            signal_kill_current(task, sig);
            return;
        }

        if (sa->handler == SIG_IGN)
            continue;

        uint64_t user_rsp = regs->userrsp;
        if (user_rsp >= USER_SPACE_END || user_rsp < USER_SPACE_START + 128 + ASYNC_SIGFRAME_SIZE)
        {
            signal_kill_current(task, SIGSEGV);
            return;
        }
        uint64_t S = ((user_rsp - 128 - ASYNC_SIGFRAME_SIZE) & ~(uint64_t)0x3F) - 8;
        if (!(task->uid ? account_user_buffer(task, S, ASYNC_SIGFRAME_SIZE, 1) :
                          user_range_mapped(task, S, ASYNC_SIGFRAME_SIZE)))
        {
            signal_kill_current(task, SIGSEGV);
            return;
        }

        uint64_t *sf = (uint64_t *)S;
        uint8_t *tramp = (uint8_t *)(S + 48);
        sf[0] = S + 48;
        sf[1] = regs->rax;
        sf[2] = regs->rip;
        sf[3] = regs->rflags;
        sf[4] = task->sig_mask;
        sf[5] = user_rsp;
        sf[7] = ASYNC_SIG_MAGIC;
        tramp[0] = 0xB8;
        tramp[1] = (uint8_t)(SYSCALL_SIGRETURN & 0xFF);
        tramp[2] = (uint8_t)((SYSCALL_SIGRETURN >> 8) & 0xFF);
        tramp[3] = 0;
        tramp[4] = 0;
        tramp[5] = 0x0F;
        tramp[6] = 0x05;
        memcpy((void *)(S + ASYNC_REGS_OFF), regs, sizeof(registers_t));
        fpu_save_state((void *)(S + ASYNC_FPU_OFF));

        task->sig_mask |= sa->mask | (1ull << sig);
        regs->rip = sa->handler;
        regs->userrsp = S;
        regs->rdi = (uint64_t)sig;
        regs->rflags &= ~0x400ULL;
        return;
    }
}

static int64_t console_read_fallback(void *buffer, uint32_t size)
{
    if (!buffer)
        return -1;
    if (!size)
        return 0;

    char *cbuf = (char *)buffer;
    uint32_t total = 0;
    while (total < size)
    {
        char c = 0;
        while (!c)
        {
            uint32_t seq = sched_io_seq();
            c = get_key();
            if (!c)
                sched_wait_io(seq, 20);
        }
        cbuf[total++] = c;
        if (c == '\n' || kbd_pending_chars() == 0)
            break;
    }
    return (int64_t)total;
}

static zen_termios_t console_tio;
static int console_tio_ready;
static int32_t console_pgrp;
static int32_t console_sid;
static volatile uint32_t console_sig_pending;

static void console_tio_init(void)
{
    if (console_tio_ready)
        return;
    memset(&console_tio, 0, sizeof(console_tio));
    console_tio.c_iflag = ZEN_ICRNL | ZEN_IXON;
    console_tio.c_oflag = ZEN_OPOST | ZEN_ONLCR;
    console_tio.c_cflag = ZEN_CS8 | ZEN_CREAD;
    console_tio.c_lflag = ZEN_ISIG | ZEN_ICANON | ZEN_ECHO | ZEN_ECHOE | ZEN_ECHOK | ZEN_IEXTEN;
    console_tio.c_cc[ZEN_VINTR] = 3;
    console_tio.c_cc[ZEN_VQUIT] = 28;
    console_tio.c_cc[ZEN_VERASE] = 127;
    console_tio.c_cc[ZEN_VKILL] = 21;
    console_tio.c_cc[ZEN_VEOF] = 4;
    console_tio.c_cc[ZEN_VTIME] = 0;
    console_tio.c_cc[ZEN_VMIN] = 1;
    console_tio.c_cc[ZEN_VSTART] = 17;
    console_tio.c_cc[ZEN_VSTOP] = 19;
    console_tio.c_cc[ZEN_VSUSP] = 26;
    console_tio_ready = 1;
}

int tty_console_intercept(char c)
{
    console_tio_init();
    if (console_pgrp <= 0 || !(console_tio.c_lflag & ZEN_ISIG))
        return 0;
    uint8_t uc = (uint8_t)c;
    int sig = 0;
    if (console_tio.c_cc[ZEN_VINTR] && uc == console_tio.c_cc[ZEN_VINTR])
        sig = SIGINT;
    else if (console_tio.c_cc[ZEN_VQUIT] && uc == console_tio.c_cc[ZEN_VQUIT])
        sig = SIGQUIT;
    else if (console_tio.c_cc[ZEN_VSUSP] && uc == console_tio.c_cc[ZEN_VSUSP])
        sig = SIGTSTP;
    if (!sig)
        return 0;
    __atomic_or_fetch(&console_sig_pending, 1u << sig, __ATOMIC_SEQ_CST);
    sched_wake_io();
    return 1;
}

void tty_daemon(void)
{
    for (;;)
    {
        uint32_t seq = sched_io_seq();
        uint32_t pend = __atomic_exchange_n(&console_sig_pending, 0, __ATOMIC_SEQ_CST);
        if (pend && console_pgrp > 0)
        {
            for (int sig = 1; sig < 32; sig++)
                if (pend & (1u << sig))
                    sched_signal_pgrp((uint64_t)console_pgrp, sig);
        }
        sched_wait_io(seq, 50);
    }
}

static void pty_signal_foreground(pty_buf_t *pty, int32_t pg, int sig)
{
    if (pg > 0 && sched_signal_pgrp((uint64_t)pg, sig) > 0)
        return;
    sched_signal_slave_holders(pty, sig);
}

int tty_console_ioctl(unsigned long req, void *argp)
{
    console_tio_init();
    task_t *c = sched_current_task();
    int32_t cpg = c ? (int32_t)c->pgid : 0;
    int32_t csid = c ? (int32_t)c->sid : 0;

    switch (req)
    {
    case ZEN_TCGETS:
        if (!argp)
            return -14;
        memcpy(argp, &console_tio, sizeof(console_tio));
        return 0;
    case ZEN_TCSETS:
    case ZEN_TCSETSW:
    case ZEN_TCSETSF:
        if (!argp)
            return -14;
        memcpy(&console_tio, argp, sizeof(console_tio));
        if (req == ZEN_TCSETSF)
            while (get_key())
                ;
        return 0;
    case ZEN_TIOCGWINSZ:
    {
        if (!argp)
            return -14;
        zen_winsize_t *ws = (zen_winsize_t *)argp;
        ws->ws_col = framebuffer_width ? (uint16_t)(framebuffer_width / 8) : 80;
        ws->ws_row = framebuffer_height ? (uint16_t)(framebuffer_height / 16) : 25;
        ws->ws_xpixel = (uint16_t)framebuffer_width;
        ws->ws_ypixel = (uint16_t)framebuffer_height;
        return 0;
    }
    case ZEN_FIONREAD:
        if (!argp)
            return -14;
        *(int *)argp = (int)kbd_pending_chars();
        return 0;
    case ZEN_TIOCGPGRP:
        if (!argp)
            return -14;
        *(int *)argp = console_pgrp > 0 ? console_pgrp : cpg;
        return 0;
    case ZEN_TIOCSPGRP:
        if (!argp)
            return -14;
        if (*(int *)argp <= 0)
            return -22;
        console_pgrp = *(int *)argp;
        return 0;
    case ZEN_TIOCSCTTY:
        console_sid = csid;
        if (console_pgrp <= 0)
            console_pgrp = cpg;
        return 0;
    case ZEN_TIOCGSID:
        if (!argp)
            return -14;
        *(int *)argp = console_sid ? console_sid : csid;
        return 0;
    case ZEN_TCFLSH:
    {
        int q = (int)(uintptr_t)argp;
        if (q == 0 || q == 2)
            while (get_key())
                ;
        return 0;
    }
    case ZEN_TIOCOUTQ:
    case ZEN_TIOCGETD:
        if (argp)
            *(int *)argp = 0;
        return 0;
    case ZEN_TIOCSWINSZ:
    case ZEN_TCSBRK:
    case ZEN_TCXONC:
    case ZEN_TIOCEXCL:
    case ZEN_TIOCNXCL:
    case ZEN_TIOCNOTTY:
    case ZEN_FIONBIO:
        return 0;
    default:
        return -25;
    }
}

static int64_t console_ioctl_fallback(unsigned long req, void *argp)
{
    return tty_console_ioctl(req, argp);
}

static int pty_push_m2s(pty_buf_t *pty, uint8_t ch)
{
    if (pty->m2s_count >= PTY_BUF_SIZE)
        return 0;
    pty->m2s_data[pty->m2s_write] = ch;
    pty->m2s_write = (pty->m2s_write + 1) % PTY_BUF_SIZE;
    pty->m2s_count++;
    return 1;
}

static uint32_t pipe_read_locked(pipe_buf_t *pipe, uint8_t *dst, uint32_t size)
{
    uint32_t first = 4096 - pipe->read_pos;
    if (first > size)
        first = size;
    memcpy(dst, pipe->data + pipe->read_pos, first);
    pipe->read_pos = (pipe->read_pos + first) % 4096;
    if (first == size)
        return first;
    uint32_t second = size - first;
    memcpy(dst + first, pipe->data + pipe->read_pos, second);
    pipe->read_pos = (pipe->read_pos + second) % 4096;
    return size;
}

static uint32_t pipe_write_locked(pipe_buf_t *pipe, const uint8_t *src, uint32_t size)
{
    uint32_t first = 4096 - pipe->write_pos;
    if (first > size)
        first = size;
    memcpy(pipe->data + pipe->write_pos, src, first);
    pipe->write_pos = (pipe->write_pos + first) % 4096;
    if (first == size)
        return first;
    uint32_t second = size - first;
    memcpy(pipe->data + pipe->write_pos, src + first, second);
    pipe->write_pos = (pipe->write_pos + second) % 4096;
    return size;
}

static int pty_pop_m2s(pty_buf_t *pty, uint8_t *out)
{
    if (pty->m2s_count == 0)
        return 0;
    if (out)
        *out = pty->m2s_data[pty->m2s_read];
    pty->m2s_read = (pty->m2s_read + 1) % PTY_BUF_SIZE;
    pty->m2s_count--;
    if (pty->m2s_ready > 0)
        pty->m2s_ready--;
    return 1;
}

static int pty_pop_m2s_tail_unready(pty_buf_t *pty)
{
    if (pty->m2s_count <= pty->m2s_ready || pty->m2s_count == 0)
        return 0;
    pty->m2s_write = (pty->m2s_write + PTY_BUF_SIZE - 1) % PTY_BUF_SIZE;
    pty->m2s_count--;
    return 1;
}

static int pty_push_s2m_nowait(pty_buf_t *pty, uint8_t ch)
{
    if (pty->s2m_count >= PTY_BUF_SIZE)
        return 0;
    pty->s2m_data[pty->s2m_write] = ch;
    pty->s2m_write = (pty->s2m_write + 1) % PTY_BUF_SIZE;
    pty->s2m_count++;
    return 1;
}

static int pty_push_s2m_wait(pty_buf_t *pty, uint8_t ch)
{
    while (1)
    {
        uint32_t seq = sched_io_seq();
        uint64_t rflags = spinlock_acquire_irqsave(&pty->lock);
        if (pty->s2m_count < PTY_BUF_SIZE)
        {
            int ok = pty_push_s2m_nowait(pty, ch);
            spinlock_release_irqrestore(&pty->lock, rflags);
            return ok;
        }
        if (!pty->master_open)
        {
            spinlock_release_irqrestore(&pty->lock, rflags);
            return 0;
        }
        spinlock_release_irqrestore(&pty->lock, rflags);
        sched_wait_io(seq, 20);
    }
}

static void pty_write_echo(pty_buf_t *pty, uint8_t ch)
{
    pty_push_s2m_nowait(pty, ch);
}

static void pty_defaults(pty_buf_t *pty)
{
    spinlock_init(&pty->lock);
    pty->iflag = ZEN_ICRNL | ZEN_IXON;
    pty->oflag = ZEN_OPOST | ZEN_ONLCR;
    pty->cflag = ZEN_CREAD | ZEN_CS8;
    pty->lflag = ZEN_ISIG | ZEN_ICANON | ZEN_ECHO | ZEN_ECHOE | ZEN_ECHOK | ZEN_IEXTEN;
    memset(pty->cc, 0, sizeof(pty->cc));
    pty->cc[ZEN_VINTR] = 3;
    pty->cc[ZEN_VQUIT] = 28;
    pty->cc[ZEN_VERASE] = 127;
    pty->cc[ZEN_VKILL] = 21;
    pty->cc[ZEN_VEOF] = 4;
    pty->cc[ZEN_VTIME] = 0;
    pty->cc[ZEN_VMIN] = 1;
    pty->cc[ZEN_VSTART] = 17;
    pty->cc[ZEN_VSTOP] = 19;
    pty->cc[ZEN_VSUSP] = 26;
    pty->ispeed = 38400;
    pty->ospeed = 38400;
}

static void pty_export_termios(pty_buf_t *pty, zen_termios_t *t)
{
    if (!pty || !t)
        return;
    uint64_t rflags = spinlock_acquire_irqsave(&pty->lock);
    memset(t, 0, sizeof(*t));
    t->c_iflag = pty->iflag;
    t->c_oflag = pty->oflag;
    t->c_cflag = pty->cflag;
    t->c_lflag = pty->lflag;
    memcpy(t->c_cc, pty->cc, sizeof(pty->cc));
    t->c_ispeed = pty->ispeed;
    t->c_ospeed = pty->ospeed;
    spinlock_release_irqrestore(&pty->lock, rflags);
}

static void pty_import_termios(pty_buf_t *pty, const zen_termios_t *t, int flush_input)
{
    if (!pty || !t)
        return;
    uint64_t rflags = spinlock_acquire_irqsave(&pty->lock);
    uint32_t old_lflag = pty->lflag;
    pty->iflag = t->c_iflag;
    pty->oflag = t->c_oflag;
    pty->cflag = t->c_cflag;
    pty->lflag = t->c_lflag;
    memcpy(pty->cc, t->c_cc, sizeof(pty->cc));
    pty->ispeed = t->c_ispeed;
    pty->ospeed = t->c_ospeed;
    if (flush_input)
    {
        pty->m2s_read = 0;
        pty->m2s_write = 0;
        pty->m2s_count = 0;
        pty->m2s_ready = 0;
        pty->eof_pending = 0;
        pty->esc_state = 0;
    }
    if ((old_lflag & ZEN_ICANON) == 0 || (pty->lflag & ZEN_ICANON) == 0)
    {
        pty->m2s_ready = pty->m2s_count;
        if ((pty->lflag & ZEN_ICANON) == 0)
        {
            pty->eof_pending = 0;
            pty->esc_state = 0;
        }
    }
    spinlock_release_irqrestore(&pty->lock, rflags);
}

static int64_t pty_slave_read_impl(pty_buf_t *pty, uint8_t *dst, uint32_t size)
{
    uint32_t n = 0;
    if (size == 0)
        return 0;

    uint64_t rflags = spinlock_acquire_irqsave(&pty->lock);
    int canonical = (pty->lflag & ZEN_ICANON) != 0;
    uint8_t vmin = pty->cc[ZEN_VMIN];
    spinlock_release_irqrestore(&pty->lock, rflags);

    if (canonical)
    {
        while (n < size)
        {
            while (1)
            {
                uint32_t seq = sched_io_seq();
                rflags = spinlock_acquire_irqsave(&pty->lock);
                if (pty->m2s_ready > 0)
                {
                    spinlock_release_irqrestore(&pty->lock, rflags);
                    break;
                }
                if (pty->eof_pending)
                {
                    pty->eof_pending = 0;
                    spinlock_release_irqrestore(&pty->lock, rflags);
                    return (int64_t)n;
                }
                if (!pty->master_open)
                {
                    spinlock_release_irqrestore(&pty->lock, rflags);
                    return (int64_t)n;
                }
                spinlock_release_irqrestore(&pty->lock, rflags);
                sched_wait_io(seq, 20);
            }
            uint8_t ch = 0;
            rflags = spinlock_acquire_irqsave(&pty->lock);
            if (!pty_pop_m2s(pty, &ch))
            {
                spinlock_release_irqrestore(&pty->lock, rflags);
                continue;
            }
            spinlock_release_irqrestore(&pty->lock, rflags);
            dst[n++] = ch;
            if (ch == '\n')
                break;
        }
        return (int64_t)n;
    }

    if (vmin == 0)
    {
        while (n < size)
        {
            uint8_t ch = 0;
            rflags = spinlock_acquire_irqsave(&pty->lock);
            if (!pty_pop_m2s(pty, &ch))
            {
                spinlock_release_irqrestore(&pty->lock, rflags);
                break;
            }
            spinlock_release_irqrestore(&pty->lock, rflags);
            dst[n++] = ch;
        }
        return (int64_t)n;
    }

    while (1)
    {
        uint32_t seq = sched_io_seq();
        rflags = spinlock_acquire_irqsave(&pty->lock);
        if (pty->m2s_count >= vmin)
        {
            spinlock_release_irqrestore(&pty->lock, rflags);
            break;
        }
        if (!pty->master_open)
        {
            int empty = (pty->m2s_count == 0);
            spinlock_release_irqrestore(&pty->lock, rflags);
            if (empty)
                return 0;
            break;
        }
        spinlock_release_irqrestore(&pty->lock, rflags);
        sched_wait_io(seq, 20);
    }

    while (n < size)
    {
        uint8_t ch = 0;
        rflags = spinlock_acquire_irqsave(&pty->lock);
        if (!pty_pop_m2s(pty, &ch))
        {
            spinlock_release_irqrestore(&pty->lock, rflags);
            break;
        }
        spinlock_release_irqrestore(&pty->lock, rflags);
        dst[n++] = ch;
    }
    return (int64_t)n;
}

static int64_t pty_master_read_impl(pty_buf_t *pty, uint8_t *dst, uint32_t size)
{
    uint32_t n = 0;
    while (n < size)
    {
        uint64_t rflags = spinlock_acquire_irqsave(&pty->lock);
        if (pty->s2m_count == 0)
        {
            spinlock_release_irqrestore(&pty->lock, rflags);
            break;
        }
        dst[n++] = pty->s2m_data[pty->s2m_read];
        pty->s2m_read = (pty->s2m_read + 1) % PTY_BUF_SIZE;
        pty->s2m_count--;
        spinlock_release_irqrestore(&pty->lock, rflags);
    }
    return (int64_t)n;
}

static int64_t pty_master_write_impl(pty_buf_t *pty, const uint8_t *src, uint32_t size)
{
    uint32_t written = 0;

    for (uint32_t i = 0; i < size; i++)
    {
        uint8_t ch = src[i];
        uint64_t rflags = spinlock_acquire_irqsave(&pty->lock);
        if (!pty->slave_open)
        {
            spinlock_release_irqrestore(&pty->lock, rflags);
            return written ? (int64_t)written : -1;
        }

        if (pty->iflag & ZEN_IGNCR)
        {
            if (ch == '\r')
            {
                spinlock_release_irqrestore(&pty->lock, rflags);
                written++;
                continue;
            }
        }
        else if ((pty->iflag & ZEN_ICRNL) && ch == '\r')
        {
            ch = '\n';
        }
        else if ((pty->iflag & ZEN_INLCR) && ch == '\n')
        {
            ch = '\r';
        }

        if (pty->lflag & ZEN_ISIG)
        {
            int sig = 0;
            if (pty->cc[ZEN_VINTR] && ch == pty->cc[ZEN_VINTR])
                sig = SIGINT;
            else if (pty->cc[ZEN_VQUIT] && ch == pty->cc[ZEN_VQUIT])
                sig = SIGQUIT;
            else if (pty->cc[ZEN_VSUSP] && ch == pty->cc[ZEN_VSUSP])
                sig = SIGTSTP;
            if (sig)
            {
                if (!(pty->lflag & ZEN_NOFLSH))
                {
                    pty->m2s_read = 0;
                    pty->m2s_write = 0;
                    pty->m2s_count = 0;
                    pty->m2s_ready = 0;
                    pty->eof_pending = 0;
                    pty->esc_state = 0;
                }
                if (pty->lflag & ZEN_ECHO)
                {
                    pty_write_echo(pty, '^');
                    pty_write_echo(pty, (uint8_t)(ch + 64));
                    pty_write_echo(pty, '\r');
                    pty_write_echo(pty, '\n');
                }
                int32_t pg = pty->pgrp;
                spinlock_release_irqrestore(&pty->lock, rflags);
                pty_signal_foreground(pty, pg, sig);
                written++;
                continue;
            }
        }

        if (pty->lflag & ZEN_ICANON)
        {
            uint8_t verase = pty->cc[ZEN_VERASE] ? pty->cc[ZEN_VERASE] : 127;
            uint8_t vkill = pty->cc[ZEN_VKILL] ? pty->cc[ZEN_VKILL] : 21;
            uint8_t veof = pty->cc[ZEN_VEOF] ? pty->cc[ZEN_VEOF] : 4;

            if (pty->esc_state == 1)
            {
                if (ch == '[' || ch == 'O')
                    pty->esc_state = 2;
                else
                    pty->esc_state = 0;
                spinlock_release_irqrestore(&pty->lock, rflags);
                written++;
                continue;
            }
            if (pty->esc_state == 2)
            {
                if (ch >= 0x40 && ch <= 0x7E)
                    pty->esc_state = 0;
                spinlock_release_irqrestore(&pty->lock, rflags);
                written++;
                continue;
            }
            if (ch == 0x1B)
            {
                pty->esc_state = 1;
                spinlock_release_irqrestore(&pty->lock, rflags);
                written++;
                continue;
            }

            if (ch != veof)
                pty->eof_pending = 0;

            if (ch == verase || ch == '\b')
            {
                if (pty_pop_m2s_tail_unready(pty) && (pty->lflag & ZEN_ECHO))
                {
                    if (pty->lflag & ZEN_ECHOE)
                    {
                        pty_write_echo(pty, '\b');
                        pty_write_echo(pty, ' ');
                        pty_write_echo(pty, '\b');
                    }
                    else
                    {
                        pty_write_echo(pty, ch);
                    }
                }
                spinlock_release_irqrestore(&pty->lock, rflags);
                written++;
                continue;
            }

            if (ch == vkill)
            {
                while (pty_pop_m2s_tail_unready(pty))
                {
                }
                if ((pty->lflag & ZEN_ECHO) && (pty->lflag & ZEN_ECHOK))
                    pty_write_echo(pty, '\n');
                spinlock_release_irqrestore(&pty->lock, rflags);
                written++;
                continue;
            }

            if (ch == veof)
            {
                if (pty->m2s_count == pty->m2s_ready)
                    pty->eof_pending = 1;
                else
                    pty->m2s_ready = pty->m2s_count;
                spinlock_release_irqrestore(&pty->lock, rflags);
                written++;
                continue;
            }
        }

        while (!pty_push_m2s(pty, ch))
        {
            if (!pty->slave_open)
            {
                spinlock_release_irqrestore(&pty->lock, rflags);
                return written ? (int64_t)written : -1;
            }
            uint32_t seq = sched_io_seq();
            spinlock_release_irqrestore(&pty->lock, rflags);
            sched_wait_io(seq, 20);
            rflags = spinlock_acquire_irqsave(&pty->lock);
        }

        if ((pty->lflag & ZEN_ICANON) && ch == '\n')
            pty->m2s_ready = pty->m2s_count;
        else if ((pty->lflag & ZEN_ICANON) == 0)
            pty->m2s_ready = pty->m2s_count;

        if (pty->lflag & ZEN_ECHO)
        {
            if (ch == '\n')
            {
                pty_write_echo(pty, '\r');
                pty_write_echo(pty, '\n');
            }
            else if (ch == '\t')
            {
                pty_write_echo(pty, ch);
            }
            else if (ch >= 32 && ch != 127)
            {
                pty_write_echo(pty, ch);
            }
        }

        spinlock_release_irqrestore(&pty->lock, rflags);
        written++;
    }

    return (int64_t)written;
}

static int64_t pty_slave_write_impl(pty_buf_t *pty, const uint8_t *src, uint32_t size)
{
    uint32_t written = 0;

    for (uint32_t i = 0; i < size; i++)
    {
        uint8_t ch = src[i];
        uint64_t rflags = spinlock_acquire_irqsave(&pty->lock);
        int master_open = pty->master_open;
        uint32_t oflag = pty->oflag;
        spinlock_release_irqrestore(&pty->lock, rflags);
        if (!master_open)
            return written ? (int64_t)written : -1;
        if ((oflag & ZEN_OPOST) && (oflag & ZEN_ONLCR) && ch == '\n')
        {
            if (!pty_push_s2m_wait(pty, '\r'))
                break;
        }
        if (!pty_push_s2m_wait(pty, ch))
            break;
        written++;
    }
    return (int64_t)written;
}


static int64_t pty_slave_read(pty_buf_t *pty, uint8_t *dst, uint32_t size)
{
    int64_t r = pty_slave_read_impl(pty, dst, size);
    sched_wake_io();
    return r;
}

static int64_t pty_master_read(pty_buf_t *pty, uint8_t *dst, uint32_t size)
{
    int64_t r = pty_master_read_impl(pty, dst, size);
    sched_wake_io();
    return r;
}

static int64_t pty_master_write(pty_buf_t *pty, const uint8_t *src, uint32_t size)
{
    int64_t r = pty_master_write_impl(pty, src, size);
    sched_wake_io();
    return r;
}

static int64_t pty_slave_write(pty_buf_t *pty, const uint8_t *src, uint32_t size)
{
    int64_t r = pty_slave_write_impl(pty, src, size);
    sched_wake_io();
    return r;
}

static void wall_clock_now(uint64_t *sec, uint32_t *nsec)
{
    static volatile int state = 0;
    static uint64_t base_real_ns;
    static uint64_t base_mono_ns;
    if (!hpet_monotonic_ns())
    {
        *sec = rtc_unix_time();
        *nsec = 0;
        return;
    }
    if (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != 2)
    {
        int expected = 0;
        if (__atomic_compare_exchange_n(&state, &expected, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        {
            base_real_ns = rtc_unix_time() * 1000000000ULL;
            base_mono_ns = hpet_monotonic_ns();
            __atomic_store_n(&state, 2, __ATOMIC_RELEASE);
        }
        else
        {
            while (__atomic_load_n(&state, __ATOMIC_ACQUIRE) != 2)
                asm volatile("pause");
        }
    }
    uint64_t mono = hpet_monotonic_ns();
    uint64_t delta = mono >= base_mono_ns ? mono - base_mono_ns : 0;
    uint64_t ns = base_real_ns + delta;
    *sec = ns / 1000000000ULL;
    *nsec = (uint32_t)(ns % 1000000000ULL);
}

static uint64_t syscall_dispatch(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5, uint64_t frame_ptr);

static int account_user_buffer(task_t *task, uint64_t address, uint64_t size, int write)
{
    if (!size)
        return 1;
    if (address < USER_SPACE_START || address >= USER_SPACE_END || size > USER_SPACE_END - address)
        return 0;
    uint64_t last = (address + size - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    for (uint64_t page = address & ~(uint64_t)(PAGE_SIZE - 1); page <= last; page += PAGE_SIZE)
        if (!user_page_accessible(task->pml4, page, write))
            return 0;
    return 1;
}

static int account_user_string(task_t *task, uint64_t address, char *copy, size_t capacity)
{
    for (size_t i = 0; i < capacity; ++i)
    {
        if (!account_user_buffer(task, address + i, 1, 0))
            return 0;
        copy[i] = *(const char *)(address + i);
        if (!copy[i])
            return 1;
    }
    return 0;
}

static const dev_entry_t *account_audio_fd(const task_t *task, uint64_t fd)
{
    if (!task->fd_table || fd >= TASK_MAX_FDS)
        return NULL;
    const fd_entry_t *entry = &task->fd_table->entries[fd];
    if (!entry->used || entry->type != FD_DEV || !entry->dev_ops)
        return NULL;
    const dev_entry_t *device = entry->dev_ops;
    return !strcmp(device->name, "dsp") || !strcmp(device->name, "dsp1") ? device : NULL;
}

static int account_file_descriptor(task_t *task, uint64_t fd)
{
    if (!task->fd_table || fd >= TASK_MAX_FDS)
        return 0;
    const fd_entry_t *entry = &task->fd_table->entries[fd];
    return entry->used && !entry->account_output_only && (entry->type == FD_FILE || entry->type == FD_DIR ||
           entry->type == FD_PTY_MASTER || entry->type == FD_PTY_SLAVE ||
           entry->type == FD_PIPE_READ || entry->type == FD_PIPE_WRITE);
}

static int account_program(task_t *task, uint64_t path, char *name, size_t capacity)
{
    if (!account_user_string(task, path, name, capacity))
        return 0;
    if (strncmp(name, "/bin/", 5))
        return vfs_account_elf_path(name, name, capacity);
    if (!name[5] || name[5] == '.')
        return 0;
    for (size_t i = 5; name[i]; ++i) {
        unsigned char c = name[i];
        if (c <= ' ' || c >= 127 || c == '/' || c == '\\' || c == ':' || c == '~')
            return 0;
    }
    return 1;
}

static int account_vector(task_t *task, uint64_t vector, uint64_t count, int terminated)
{
    char value[512];
    if (!vector)
        return !count || terminated;
    for (uint64_t i = 0; i < count; ++i) {
        uint64_t address = vector + i * sizeof(uint64_t);
        if (!account_user_buffer(task, address, sizeof(uint64_t), 0))
            return 0;
        uint64_t str = *(const uint64_t *)address;
        if (!str)
            return terminated;
        if (!account_user_string(task, str, value, sizeof(value)))
            return 0;
    }
    return !terminated;
}

static int account_pty_ioctl(task_t *task, uint64_t fd, uint64_t request, uint64_t address)
{
    if (!account_file_descriptor(task, fd))
        return 0;
    int type = task->fd_table->entries[fd].type;
    if (type != FD_PTY_MASTER && type != FD_PTY_SLAVE)
        return 0;
    switch (request) {
    case ZEN_TIOCSCTTY:
    case ZEN_TCFLSH:
        return 1;
    case ZEN_TIOCSWINSZ:
        return account_user_buffer(task, address, sizeof(zen_winsize_t), 0);
    case ZEN_TIOCGWINSZ:
        return account_user_buffer(task, address, sizeof(zen_winsize_t), 1);
    case ZEN_TCGETS:
        return account_user_buffer(task, address, sizeof(zen_termios_t), 1);
    case ZEN_TCSETS: case ZEN_TCSETSW: case ZEN_TCSETSF:
        return account_user_buffer(task, address, sizeof(zen_termios_t), 0);
    case ZEN_FIONREAD: case ZEN_TIOCGPGRP: case ZEN_TIOCGSID:
        return account_user_buffer(task, address, sizeof(int), 1);
    case ZEN_TIOCSPGRP:
        return account_user_buffer(task, address, sizeof(int), 0) &&
               *(const int *)address > 0 && sched_owns_account_pgrp(*(const int *)address);
    default:
        return 0;
    }
}

static uint64_t account_syscall(task_t *task, uint64_t num, uint64_t a, uint64_t b,
                                uint64_t c, uint64_t d, uint64_t e, uint64_t frame)
{
    char first[256], second[256];
    int path_write;
    switch (num)
    {
    case SYSCALL_GETUID: case SYSCALL_GETGID: case SYSCALL_GETEUID: case SYSCALL_GETEGID:
    case SYSCALL_GETPID: case SYSCALL_GETTID: case SYSCALL_EXIT: case SYSCALL_YIELD:
    case SYSCALL_SLEEP: case SYSCALL_GETPPID: case SYSCALL_FORK:
    case SYSCALL_SETPGID: case SYSCALL_GETPGID: case SYSCALL_GETSID: case SYSCALL_SETSID:
    case SYSCALL_NETWORK_INFO: case SYSCALL_PROCESS_INFO: case SYSCALL_GET_ENTROPY:
    case SYSCALL_HARDWARE_INFO:
    case SYSCALL_ACCOUNT_HOME:
    case SYSCALL_SIGRETURN:
        break;

    case SYSCALL_NANOSLEEP:
        if (!account_user_buffer(task, a, sizeof(timespec_t), 0))
            return -14;
        if (((const timespec_t *)a)->tv_sec < 0 || ((const timespec_t *)a)->tv_nsec < 0 ||
            ((const timespec_t *)a)->tv_nsec >= 1000000000)
            return -22;
        break;
    case SYSCALL_EXEC:
        if (!account_program(task, a, first, sizeof(first)) || b > 32 ||
            !account_vector(task, c, b, 0) || !account_vector(task, d, 96, 1))
            return -13;
        a = (uint64_t)first;
        break;
    case SYSCALL_SPAWN:
        if (!account_program(task, a, first, sizeof(first)) ||
            b > 32 || !account_vector(task, c, b, 0))
            return -1;
        a = (uint64_t)first;
        break;
    case SYSCALL_WAIT_PID:
        if (b && !account_user_buffer(task, b, sizeof(int), 1))
            return -14;
        break;
    case SYSCALL_KILL:
        if ((int64_t)a <= 0 || b == 0 || b >= NSIG)
            return -1;
        break;
    case SYSCALL_PTY_OPEN:
        if (!account_user_buffer(task, a, sizeof(int), 1))
            return -14;
        break;
    case SYSCALL_PIPE:
        if (!account_user_buffer(task, a, 2 * sizeof(int), 1))
            return -14;
        break;
    case SYSCALL_POLL:
        if (b > TASK_MAX_FDS || !account_user_buffer(task, a, b * sizeof(pollfd_t), 1))
            return -14;
        for (size_t i = 0; i < b; ++i) {
            int fd = ((const pollfd_t *)a)[i].fd;
            if (fd >= 0 && !account_file_descriptor(task, (uint64_t)fd))
                return -9;
        }
        break;
    case SYSCALL_IOCTL:
    {
        const dev_entry_t *audio = account_audio_fd(task, a);
        if (audio)
        {
            if (!harp_session_has_input(task->uid) || !audio->ioctl ||
                b < AUDIO_IOC_SET_RATE || b > AUDIO_IOC_SET_MUTE)
                return -13;
            int write = b == AUDIO_IOC_GET_RATE || b == AUDIO_IOC_GET_VOLUME ||
                        b == AUDIO_IOC_GET_NAME || b == AUDIO_IOC_GET_MUTE;
            char name[AUDIO_NAME_BYTES];
            uint32_t value = 0;
            void *result = b == AUDIO_IOC_GET_NAME ? (void *)name : &value;
            unsigned size = b == AUDIO_IOC_GET_NAME ? sizeof(name) : sizeof(value);
            if (!account_user_buffer(task, c, size, write))
                return -14;
            if (!write)
                memcpy(result, (const void *)c, size);
            int rc = audio->ioctl(b, result);
            if (!rc && write)
                memcpy((void *)c, result, size);
            return rc;
        }
        if (!account_pty_ioctl(task, a, b, c))
            return -25;
        break;
    }
    case SYSCALL_FD_CONTROL:
        if (!account_file_descriptor(task, a))
            return -9;
        break;
    case SYSCALL_DUP: case SYSCALL_DUP2:
        if (!account_file_descriptor(task, a) || (num == SYSCALL_DUP2 && b >= TASK_MAX_FDS))
            return -9;
        break;
    case SYSCALL_SIGPROCMASK:
        if ((b && !account_user_buffer(task, b, sizeof(uint64_t), 0)) ||
            (c && !account_user_buffer(task, c, sizeof(uint64_t), 1)))
            return -14;
        break;
    case SYSCALL_ARCH_PRCTL:
        if (a != ARCH_SET_FS || (b && !account_user_buffer(task, b, 1, 0)))
            return -22;
        break;

    case SYSCALL_SIGACTION:
        if (b)
        {
            if (!account_user_buffer(task, b, sizeof(zen_sigaction_t), 0))
                return -14;
            uint64_t handler = ((const zen_sigaction_t *)b)->handler;
            if (handler != SIG_DFL && handler != SIG_IGN && !account_user_buffer(task, handler, 1, 0))
                return -14;
        }
        if (c && !account_user_buffer(task, c, sizeof(zen_sigaction_t), 1))
            return -14;
        break;

    case SYSCALL_MMAP:
        if (a >= USER_MMAP_END || !b || b > USER_MMAP_END - USER_MMAP_START ||
            (c & ~7ULL) || (d != 0x22 && d != 0x32) ||
            ((d & 0x10) && (a < USER_MMAP_START || b > USER_MMAP_END - a)))
            return -22;
        break;

    case SYSCALL_MUNMAP:
        if (a < USER_MMAP_START || a >= USER_MMAP_END || !b || b > USER_MMAP_END - a)
            return -22;
        break;

    case SYSCALL_MPROTECT:
        if (a < USER_SPACE_START || a >= USER_MMAP_END || !b || b > USER_MMAP_END - a ||
            (c & ~7ULL) || !account_user_buffer(task, a, b, 0))
            return -22;
        break;

    case SYSCALL_UNAME:
        if (!account_user_buffer(task, a, sizeof(utsname_t), 1))
            return -14;
        break;
    case SYSCALL_SYSINFO:
        if (!account_user_buffer(task, a, sizeof(sysinfo_t), 1))
            return -14;
        break;
    case SYSCALL_CPUSTAT:
        if (!account_user_buffer(task, a, sizeof(cpustat_t), 1))
            return -14;
        break;
    case SYSCALL_DISPLAY_INFO:
        if (!account_user_buffer(task, a, sizeof(fb_info_t), 1))
            return -14;
        break;
    case SYSCALL_CLOCK_GETTIME:
        if (!account_user_buffer(task, b, sizeof(timespec_t), 1))
            return -14;
        break;
    case SYSCALL_GETTIMEOFDAY:
        if ((a && !account_user_buffer(task, a, sizeof(timeval_t), 1)) ||
            (b && !account_user_buffer(task, b, 2 * sizeof(int32_t), 1)))
            return -14;
        break;

    case SYSCALL_OPEN: case SYSCALL_OPENDIR: case SYSCALL_STAT: case SYSCALL_CHDIR:
    case SYSCALL_MKDIR: case SYSCALL_RMDIR: case SYSCALL_DELETE: case SYSCALL_RENAME:
        if (!account_user_string(task, a, first, sizeof(first)))
            return -14;
        path_write = (num == SYSCALL_OPEN && (b & (3 | 0x40 | 0x200))) ||
                      num == SYSCALL_MKDIR || num == SYSCALL_RMDIR ||
                      num == SYSCALL_DELETE || num == SYSCALL_RENAME;
        int audio = num == SYSCALL_OPEN && (b & ~(uint64_t)0x80001) == 0 && (b & 1) &&
                    (!strcmp(first, "/dev/dsp") || !strcmp(first, "/dev/dsp1"));
        if (audio ? !harp_session_has_input(task->uid) : !vfs_account_path_allowed(first, path_write))
            return -13;
        a = (uint64_t)first;
        if (num == SYSCALL_STAT && !account_user_buffer(task, b, sizeof(stat_t), 1))
            return -14;
        if (num == SYSCALL_RENAME)
        {
            if (!account_user_string(task, b, second, sizeof(second)))
                return -14;
            if (!vfs_account_path_allowed(second, 1))
                return -13;
            b = (uint64_t)second;
        }
        break;

    case SYSCALL_READ: case SYSCALL_WRITE:
        if (num == SYSCALL_WRITE && account_audio_fd(task, a))
        {
            if (!harp_session_has_input(task->uid))
                return -13;
            if (c > 16384 || (c & 3) || !account_user_buffer(task, b, c, 0))
                return -22;
            void *pcm = c ? kmalloc(c) : NULL;
            if (c && !pcm)
                return -12;
            if (c)
                memcpy(pcm, (const void *)b, c);
            const dev_entry_t *audio = account_audio_fd(task, a);
            int result = 0;
            if (c)
            {
                result = audio && audio->write && audio->write(pcm, c) == 0 ? (int)c : -5;
                kfree(pcm);
            }
            return result;
        }
        if (!account_file_descriptor(task, a) &&
            !(num == SYSCALL_WRITE && task->fd_table && (a == 1 || a == 2) &&
              task->fd_table->entries[a].used && task->fd_table->entries[a].account_output_only))
            return -9;
        if (c > UINT32_MAX || !account_user_buffer(task, b, c, num == SYSCALL_READ))
            return -14;
        break;

    case SYSCALL_CLOSE:
        if (account_audio_fd(task, a))
            break;
        if (task->fd_table && (a == 1 || a == 2) && task->fd_table->entries[a].used &&
            task->fd_table->entries[a].account_output_only)
            break;
        if (!account_file_descriptor(task, a))
            return -9;
        break;
    case SYSCALL_CLOSEDIR: case SYSCALL_FSYNC: case SYSCALL_LSEEK:
        if (!account_file_descriptor(task, a))
            return -9;
        break;
    case SYSCALL_FSTAT: case SYSCALL_READDIR:
        if (!account_file_descriptor(task, a))
            return -9;
        if (!account_user_buffer(task, b, num == SYSCALL_FSTAT ? sizeof(stat_t) : sizeof(zen_dirent_t), 1))
            return -14;
        break;
    case SYSCALL_GETCWD:
        if (!b || !account_user_buffer(task, a, b, 1))
            return -14;
        break;

    default:
        return -1;
    }
    return syscall_dispatch(num, a, b, c, d, e, frame);
}

uint64_t syscall_handler(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5, uint64_t frame_ptr)
{
    uint64_t ret;
    task_t *caller = sched_current_task();
    if (num == HARP_SESSION_CALL)
        ret = harp_session_dispatch(caller, arg1, arg2, arg3, arg4);
    else if (caller && caller->uid)
        ret = account_syscall(caller, num, arg1, arg2, arg3, arg4, arg5, frame_ptr);
    else
        ret = syscall_dispatch(num, arg1, arg2, arg3, arg4, arg5, frame_ptr);
    if (num != SYSCALL_SIGRETURN && frame_ptr)
    {
        task_t *cur = sched_current_task();
        if (cur && cur->sig_pending)
            signal_deliver_on_return(cur, (uint64_t *)frame_ptr, &ret);
    }
    return ret;
}

static uint64_t syscall_dispatch(uint64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3, uint64_t arg4, uint64_t arg5, uint64_t frame_ptr)
{
    switch (num)
    {
    case SYSCALL_EXEC:
    {
        const char *filename = (const char *)arg1;
        int argc = (int)arg2;
        char **argv = (char **)arg3;
        char **envp = (char **)arg4;
        if (!filename)
            return -1;
        return elf_execve_replace(filename, argc, argv, envp);
    }

    case SYSCALL_SPAWN:
    {
        const char *filename = (const char *)arg1;
        int argc = (int)arg2;
        char **argv = (char **)arg3;
        task_t *current = sched_current_task();
        if (!filename || !current)
            return -1;
        return elf_spawn(filename, argc, argv, current);
    }

    case SYSCALL_SPAWN_ACCOUNT:
    {
        task_t *current = sched_current_task();
        char username[32], home[40];
        if (!current || current->uid || arg4 < 1000 || arg4 > UINT32_MAX)
            return -1;
        if (!account_user_string(current, arg5, username, sizeof(username)) || !username[0])
            return -22;
        for (size_t i = 0; username[i]; ++i)
        {
            char c = username[i];
            if (!((c >= 'a' && c <= 'z') || (i && ((c >= '0' && c <= '9') || c == '_'))))
                return -22;
        }
        snprintf(home, sizeof(home), "/home/%s", username);
        fd_entry_t info = {0};
        if (vfs_opendir_entry(home, &info) < 0)
            return -2;
        vfs_closedir_entry(&info);
        return elf_spawn_as((const char *)arg1, (int)arg2, (char **)arg3, current, (uint32_t)arg4, home);
    }

    case SYSCALL_END_ACCOUNT:
        if (!arg1 || arg1 > UINT32_MAX)
            return -22;
        sched_end_account((uint32_t)arg1);
        harp_session_clear_account((uint32_t)arg1);
        return 0;

    case SYSCALL_FD_CONTROL:
    {
        task_t *task = sched_current_task();
        if (!task || !task->fd_table || arg1 >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *entry = &task->fd_table->entries[arg1];
        if (!entry->used && (arg1 > 2 || task->uid))
            return -9;
        switch (arg2)
        {
        case 1:
            return !!entry->cloexec;
        case 2:
            if (arg3 & ~1ULL)
                return -22;
            if (!entry->used)
                return -9;
            entry->cloexec = !!arg3;
            return 0;
        case 3:
            if (entry->type == FD_INET_SOCK)
                return 2 | (zsock_get_nonblock(entry->isock) ? 04000 : 0);
            if (entry->type == FD_UNIX_SOCK)
            {
                unix_sock_t *socket = entry->usock;
                uint64_t flags = spinlock_acquire_irqsave(&socket->lock);
                int result = 2 | (socket->nonblock ? 04000 : 0);
                spinlock_release_irqrestore(&socket->lock, flags);
                return result;
            }
            if (entry->type == FD_FILE)
                return entry->file->writable ? 2 : 0;
            if (entry->type == FD_PIPE_WRITE)
                return 1;
            return 0;
        case 4:
            if (entry->type == FD_INET_SOCK)
                zsock_set_nonblock(entry->isock, !!(arg3 & 04000));
            else if (entry->type == FD_UNIX_SOCK)
                return unix_sock_set_nonblock(entry->usock, !!(arg3 & 04000));
            return 0;
        case 0: case 1030:
            return duplicate_fd(task, (int)arg1, (int)arg3, arg2 == 1030);
        default:
            return -22;
        }
    }

    case SYSCALL_FD_NOINHERIT:
    {
        task_t *task = sched_current_task();
        if (!task || !task->fd_table || arg1 >= TASK_MAX_FDS || !task->fd_table->entries[arg1].used)
            return -9;
        task->fd_table->entries[arg1].cloexec = 1;
        return 0;
    }

    case SYSCALL_EXIT:
    {
        task_t *current = sched_current_task();
        if (current)
        {
            current->exit_code = (int)arg1;
            current->state = TASK_DEAD;
        }
        sched_yield();
        return 0;
    }

    case SYSCALL_THREAD_EXIT:
    {
        task_t *current = sched_current_task();
        if (current)
        {
            current->exit_code = (int)arg1;
            current->clean_exit = 1;
            current->state = TASK_DEAD;
        }
        sched_yield();
        return 0;
    }

    case SYSCALL_CLONE_THREAD:
        return (uint64_t)(int64_t)sched_clone_thread(arg1, arg2, arg3);

    case SYSCALL_GETTID:
    {
        task_t *current = sched_current_task();
        return current ? current->pid : 0;
    }

    case SYSCALL_TGKILL:
    {
        int sig = (int)arg3;
        if (sig < 0 || sig >= NSIG)
            return (uint64_t)(int64_t)-22;
        if (sig == 0)
            return 0;
        return sched_signal(arg2, sig) == 0 ? 0 : (uint64_t)(int64_t)-3;
    }

    case SYSCALL_GETPID:
    {
        task_t *current = sched_current_task();
        return current ? task_tgid(current) : 0;
    }

    case SYSCALL_GETPPID:
    {
        task_t *current = sched_current_task();
        if (!current || current->parent_pid == TASK_NO_PARENT)
            return 1;
        return current->parent_pid;
    }

    case SYSCALL_YIELD:
    {
        sched_yield();
        return 0;
    }

    case SYSCALL_LS:
    {
        char *buf = (char *)arg1;
        size_t buf_size = (size_t)arg2;
        if (!buf || buf_size == 0)
            return -1;
        return vfs_list(buf, buf_size);
    }

    case SYSCALL_GETKEY:
        return (uint64_t)get_key();

    case SYSCALL_PRINTS:
    {
        const char *str = (const char *)arg1;
        uint32_t len = arg2;
        if (!str || len > 4096)
            return -1;
        for (uint32_t i = 0; i < len && str[i]; i++)
        {
            printc(str[i]);
        }
        return 0;
    }

    case SYSCALL_MOUSE_X:
        return mouse_x();

    case SYSCALL_MOUSE_Y:
        return mouse_y();

    case SYSCALL_MOUSE_BTN:
        return mouse_button();

    case SYSCALL_MOUSE_SET_POS:
        mouse_set_pos((uint32_t)arg1, (uint32_t)arg2);
        return 0;

    case SYSCALL_SPEAKER:
        speaker_play((uint32_t)arg1);
        return 0;

    case SYSCALL_SPEAKER_OFF:
        speaker_pause();
        return 0;

    case SYSCALL_OPEN:
    {
        const char *filename = (const char *)arg1;
        int flags = (int)arg2;
        if (!filename)
            return -22;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;

        if (flags & 0200000)
        {
            if (vfs_stat(filename) < 0)
                return -2;
            int fd = fd_alloc(cur->fd_table);
            if (fd < 0)
                return -24;
            fd_entry_t *e = &cur->fd_table->entries[fd];
            if (vfs_opendir_entry(filename, e) < 0)
                return -20;
            return fd;
        }

        int exists = vfs_stat(filename) == 0;
        if ((flags & 0x40) && (flags & 0x80) && exists)
            return -17;

        int write_mode = 0;
        if (flags & 0x01)
            write_mode = 1;
        if (flags & 0x02)
            write_mode = 1;
        if (flags & 0x200)
            write_mode = 2;
        if ((flags & 0x40) && !exists)
        {
            if (vfs_create(filename) < 0)
                return -2;
            exists = 1;
        }
        if (!exists)
            return -2;
        int fd = fd_alloc(cur->fd_table);
        if (fd < 0)
            return -24;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (vfs_open_entry(filename, write_mode, e) < 0)
        {
            fd_entry_t dir_tmp;
            memset(&dir_tmp, 0, sizeof(dir_tmp));
            if (vfs_opendir_entry(filename, &dir_tmp) == 0)
            {
                vfs_closedir_entry(&dir_tmp);
                return -21;
            }
            return -2;
        }
        e->cloexec = (flags & 02000000) != 0;
        return fd;
    }

    case SYSCALL_READ:
    {
        int fd = (int)arg1;
        void *buffer = (void *)arg2;
        uint32_t size = (uint32_t)arg3;
        if (!buffer)
            return -22;
        task_t *cur = sched_current_task();
        fd_entry_t *e = NULL;
        if (cur && cur->fd_table && fd >= 0 && fd < TASK_MAX_FDS)
        {
            fd_entry_t *cand = &cur->fd_table->entries[fd];
            if (cand->used)
                e = cand;
        }
        if (fd == 0 && !e)
            return console_read_fallback(buffer, size);
        if (!e)
            return -9;
        if (e->type == FD_STDIO)
        {
            if (e->stdio_fd == 0)
                return console_read_fallback(buffer, size);
            return -9;
        }
        if (e->type == FD_PTY_SLAVE)
        {
            return pty_slave_read(e->pty, (uint8_t *)buffer, size);
        }
        if (e->type == FD_PTY_MASTER)
        {
            return pty_master_read(e->pty, (uint8_t *)buffer, size);
        }
        if (e->type == FD_INET_SOCK)
            return zsock_recv(e->isock, buffer, size);
        if (e->type == FD_UNIX_SOCK)
        {
            int r = unix_sock_read(e->usock, buffer, size);
            return r < 0 ? -11 : r;
        }
        if (e->type == FD_PIPE_READ)
        {
            uint8_t *cbuf = (uint8_t *)buffer;
            uint32_t n = 0;
            while (n < size)
            {
                uint32_t seq = sched_io_seq();
                uint64_t rflags = spinlock_acquire_irqsave(&e->pipe->lock);
                if (e->pipe->count == 0)
                {
                    int write_closed = e->pipe->write_closed;
                    spinlock_release_irqrestore(&e->pipe->lock, rflags);
                    if (write_closed || n > 0)
                        break;
                    sched_wait_io(seq, 20);
                    continue;
                }
                uint32_t chunk = size - n;
                if (chunk > e->pipe->count)
                    chunk = e->pipe->count;
                n += pipe_read_locked(e->pipe, cbuf + n, chunk);
                e->pipe->count -= chunk;
                spinlock_release_irqrestore(&e->pipe->lock, rflags);
                sched_wake_io();
            }
            return (int64_t)n;
        }
        if (e->type == FD_DEV)
        {
            struct dev_entry *d = e->dev_ops;
            if (!d || !d->read)
                return 0;
            uint8_t *kbuf = (uint8_t *)kmalloc(4096);
            if (!kbuf)
                return -12;
            uint32_t total = 0;
            while (total < size)
            {
                uint32_t chunk = size - total;
                if (chunk > 4096)
                    chunk = 4096;
                uint32_t got = 0;
                d->read(kbuf, chunk, &got);
                if (got == 0)
                    break;
                memcpy((uint8_t *)buffer + total, kbuf, got);
                total += got;
            }
            kfree(kbuf);
            return (int64_t)total;
        }
        if (e->type != FD_FILE)
            return e->type == FD_DIR ? -21 : -9;
        if (size == 0)
            return 0;
        uint8_t *ubuf = (uint8_t *)buffer;

        uint32_t kcap = size > 4096 ? (uint32_t)(254 * 512) : 4096;
        uint8_t *kbuf = (uint8_t *)kmalloc(kcap);
        if (!kbuf && kcap > 4096)
        {
            kcap = 4096;
            kbuf = (uint8_t *)kmalloc(kcap);
        }
        if (!kbuf)
            return -12;
        uint32_t total = 0;
        while (total < size)
        {
            uint32_t chunk = size - total;
            if (chunk > kcap)
                chunk = kcap;
            uint32_t bytes_read = 0;
            int ret = vfs_read_entry(e, kbuf, chunk, &bytes_read);
            if (ret < 0)
            {
                kfree(kbuf);
                return (total > 0) ? (int64_t)total : -5;
            }
            if (bytes_read == 0)
                break;
            memcpy(ubuf + total, kbuf, bytes_read);
            total += bytes_read;
            if (bytes_read < chunk)
                break;
            if (total < size)
                sched_yield();
        }
        kfree(kbuf);
        return (int64_t)total;
    }

    case SYSCALL_WRITE:
    {
        int fd = (int)arg1;
        const void *buffer = (const void *)arg2;
        uint32_t size = (uint32_t)arg3;
        if (!buffer)
            return -22;
        task_t *cur = sched_current_task();
        fd_entry_t *e = NULL;
        if (cur && cur->fd_table && fd >= 0 && fd < TASK_MAX_FDS)
        {
            fd_entry_t *cand = &cur->fd_table->entries[fd];
            if (cand->used)
                e = cand;
        }
        if ((fd == 1 || fd == 2) && !e)
        {
            const char *p = (const char *)buffer;
            for (uint32_t i = 0; i < size; i++)
            {
                printc(p[i]);
                //serial_write_char(p[i]);
            }
            return (int64_t)size;
        }
        if (!e)
            return -9;
        if (e->type == FD_STDIO)
        {
            if (e->stdio_fd == 1 || e->stdio_fd == 2)
            {
                const char *p = (const char *)buffer;
                for (uint32_t i = 0; i < size; i++)
                    printc(p[i]);
                return (int64_t)size;
            }
            return -9;
        }
        if (e->type == FD_PTY_SLAVE)
        {
            return pty_slave_write(e->pty, (const uint8_t *)buffer, size);
        }
        if (e->type == FD_PTY_MASTER)
        {
            return pty_master_write(e->pty, (const uint8_t *)buffer, size);
        }
        if (e->type == FD_INET_SOCK)
            return zsock_send(e->isock, buffer, size);
        if (e->type == FD_UNIX_SOCK)
        {
            int r = unix_sock_write(e->usock, buffer, size);
            return r < 0 ? -32 : r;
        }
        if (e->type == FD_PIPE_WRITE)
        {
            const uint8_t *cbuf = (const uint8_t *)buffer;
            uint32_t total = 0;
            while (total < size)
            {
                while (1)
                {
                    uint32_t seq = sched_io_seq();
                    uint64_t rflags = spinlock_acquire_irqsave(&e->pipe->lock);
                    if (e->pipe->read_closed)
                    {
                        spinlock_release_irqrestore(&e->pipe->lock, rflags);
                        return total ? (int64_t)total : -32;
                    }
                    uint32_t space = 4096 - e->pipe->count;
                    if (space)
                    {
                        uint32_t chunk = size - total;
                        if (chunk > space)
                            chunk = space;
                        total += pipe_write_locked(e->pipe, cbuf + total, chunk);
                        e->pipe->count += chunk;
                        spinlock_release_irqrestore(&e->pipe->lock, rflags);
                        sched_wake_io();
                        break;
                    }
                    spinlock_release_irqrestore(&e->pipe->lock, rflags);
                    sched_wait_io(seq, 20);
                }
            }
            return (int64_t)total;
        }
        if (e->type == FD_DEV)
        {
            struct dev_entry *d = e->dev_ops;
            if (!d || !d->write)
                return -9;
            if (d->write(buffer, size) < 0)
                return -5;
            return (int64_t)size;
        }
        if (e->type != FD_FILE)
            return e->type == FD_DIR ? -21 : -9;
        if (size == 0)
            return 0;
        const uint8_t *ubuf = (const uint8_t *)buffer;
        uint8_t *kbuf = (uint8_t *)kmalloc(4096);
        if (!kbuf)
            return -12;
        uint32_t total = 0;
        while (total < size)
        {
            uint32_t chunk = size - total;
            if (chunk > 4096)
                chunk = 4096;
            memcpy(kbuf, ubuf + total, chunk);
            int ret = vfs_write_entry(e, kbuf, chunk);
            if (ret < 0)
            {
                kfree(kbuf);
                return (total > 0) ? (int64_t)total : -5;
            }
            total += chunk;
            if (total < size)
                sched_yield();
        }
        kfree(kbuf);
        return (int64_t)total;
    }

    case SYSCALL_CLOSE:
    {
        int fd = (int)arg1;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        if (fd < 3 && !cur->fd_table->entries[fd].used)
            return 0;
        if (!cur->fd_table->entries[fd].used)
            return -9;
        return fd_close(cur->fd_table, fd);
    }

    case SYSCALL_LSEEK:
    {
        int fd = (int)arg1;
        int32_t offset = (int32_t)arg2;
        int whence = (int)arg3;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        if (fd == 0 || fd == 1 || fd == 2)
            return -29;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used)
            return -9;
        if (e->type != FD_FILE)
            return -29;
        return vfs_lseek_entry(e, offset, whence);
    }

    case SYSCALL_CREATE:
    {
        const char *filename = (const char *)arg1;
        if (!filename)
            return -22;
        if (vfs_stat(filename) == 0)
            return -17;
        return vfs_create(filename) < 0 ? -2 : 0;
    }

    case SYSCALL_DELETE:
    {
        const char *filename = (const char *)arg1;
        if (!filename)
            return -22;
        int ret = vfs_delete(filename);
        if (ret == 0)
            return 0;
        fd_entry_t tmp;
        memset(&tmp, 0, sizeof(tmp));
        if (vfs_opendir_entry(filename, &tmp) == 0)
        {
            vfs_closedir_entry(&tmp);
            return -21;
        }
        return -2;
    }

    case SYSCALL_RENAME:
    {
        const char *old_path = (const char *)arg1;
        const char *new_path = (const char *)arg2;
        if (!old_path || !new_path)
            return -22;
        int ret = vfs_rename(old_path, new_path);
        if (ret == 0 || ret < -1)
            return ret;
        return vfs_stat(old_path) < 0 ? -2 : -5;
    }

    case SYSCALL_FTRUNCATE:
    {
        int fd = (int)arg1;
        uint32_t size = (uint32_t)arg2;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_FILE)
            return -9;
        return vfs_truncate_entry(e, size) < 0 ? -5 : 0;
    }

    case SYSCALL_FSYNC:
    {
        int fd = (int)arg1;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_FILE)
            return -9;
        return vfs_sync_entry(e) < 0 ? -5 : 0;
    }

    case SYSCALL_STATFS:
    {
        const char *path = (const char *)arg1;
        statfs_t *buf = (statfs_t *)arg2;
        if (!path || !buf)
            return -22;

        vfs_statfs_t st;
        memset(&st, 0, sizeof(st));
        if (vfs_statfs(path, &st) < 0)
            return -2;

        memset(buf, 0, sizeof(*buf));
        buf->f_type = st.f_type;
        buf->f_bsize = st.f_bsize;
        buf->f_blocks = st.f_blocks;
        buf->f_bfree = st.f_bfree;
        buf->f_bavail = st.f_bavail;
        buf->f_files = st.f_files;
        buf->f_ffree = st.f_ffree;
        buf->f_fsid = st.f_fsid;
        buf->f_namelen = st.f_namelen;
        buf->f_frsize = st.f_frsize;
        buf->f_flags = st.f_flags;
        return 0;
    }

    case SYSCALL_FSTATFS:
    {
        int fd = (int)arg1;
        statfs_t *buf = (statfs_t *)arg2;
        if (!buf)
            return -22;

        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table || fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used)
            return -9;

        memset(buf, 0, sizeof(*buf));
        if (e->type == FD_FILE || e->type == FD_DIR)
        {
            uint64_t bsize = 0, blocks = 0, free_blocks = 0;
            if (fat_statfs_vol(0, &bsize, &blocks, &free_blocks) < 0)
                return -5;
            buf->f_type = 0x4D44;
            buf->f_bsize = bsize;
            buf->f_frsize = bsize;
            buf->f_blocks = blocks;
            buf->f_bfree = free_blocks;
            buf->f_bavail = free_blocks;
            buf->f_fsid = 0;
            buf->f_namelen = 255;
            return 0;
        }
        if (e->type == FD_DEV || e->type == FD_PTY_MASTER || e->type == FD_PTY_SLAVE)
        {
            buf->f_type = 0xDEAF;
            buf->f_bsize = 4096;
            buf->f_frsize = 4096;
            buf->f_namelen = 255;
            return 0;
        }
        return -95;
    }

    case SYSCALL_PRCTL:
    {
        int option = (int)arg1;
        task_t *cur = sched_current_task();
        if (!cur)
            return -3;

        switch (option)
        {
        case ZEN_PR_GET_NAME:
        {
            char *name = (char *)arg2;
            if (!name)
                return -22;
            strncpy(name, cur->name, 15);
            name[15] = '\0';
            return 0;
        }
        case ZEN_PR_SET_NAME:
        {
            const char *name = (const char *)arg2;
            if (!name)
                return -22;
            strncpy(cur->name, name, sizeof(cur->name) - 1);
            cur->name[sizeof(cur->name) - 1] = '\0';
            return 0;
        }
        case ZEN_PR_GET_NO_NEW_PRIVS:
            return 0;
        case ZEN_PR_SET_NO_NEW_PRIVS:
            return 0;
        case ZEN_PR_CAPBSET_READ:
        case ZEN_PR_CAPBSET_DROP:
        case ZEN_PR_CAP_AMBIENT:
            return 0;
        default:
            return -38;
        }
    }

    case SYSCALL_SYSINFO:
    {
        sysinfo_t *info = (sysinfo_t *)arg1;
        if (!info)
            return -22;
        memset(info, 0, sizeof(*info));
        info->uptime = (int64_t)(hpet_monotonic_ns() / 1000000000ULL);
        info->totalram = get_total_memory();
        info->freeram = get_free_memory();
        info->mem_unit = 1;
        task_t *task = sched_current_task();
        if (task && task->uid) {
            info->procs = sched_account_task_count(task->uid);
        } else {
            info->procs = (uint16_t)sched_task_count();
            sched_loadavg(info->loads);
        }
        return 0;
    }

    case SYSCALL_CPUSTAT:
    {
        cpustat_t *cs = (cpustat_t *)arg1;
        task_t *cur = sched_current_task();
        if (!cs || !cur || !user_range_mapped(cur, (uint64_t)cs, sizeof(*cs)))
            return -14;
        memset(cs, 0, sizeof(*cs));
        cs->ncpu = sched_cpu_count();
        if (!cur->uid)
            for (uint32_t i = 0; i < cs->ncpu; i++)
                cs->busy_pct[i] = sched_cpu_busy_pct(i);
        return 0;
    }

    case SYSCALL_SCHED_GETAFFINITY:
    {
        pid_t pid = (pid_t)arg1;
        size_t cpusetsize = (size_t)arg2;
        uint8_t *mask = (uint8_t *)arg3;
        if (!mask || cpusetsize == 0 || cpusetsize > 128)
            return -22;
        if (pid < 0)
            return -3;
        memset(mask, 0, cpusetsize);
        uint32_t cpu_count = smp_cpu_count();
        if (cpu_count == 0)
            cpu_count = 1;
        size_t max_bits = cpusetsize * 8;
        for (uint32_t i = 0; i < cpu_count && i < max_bits; i++)
            mask[i / 8] |= (uint8_t)(1U << (i % 8));
        return 0;
    }

    case SYSCALL_SCHED_SETAFFINITY:
    {
        pid_t pid = (pid_t)arg1;
        size_t cpusetsize = (size_t)arg2;
        const uint8_t *mask = (const uint8_t *)arg3;
        task_t *cur = sched_current_task();
        if (!cur || !mask || cpusetsize == 0 || cpusetsize > 128)
            return -22;
        if (pid != 0 && (uint64_t)pid != cur->pid)
            return -38;

        uint32_t cpu_count = smp_cpu_count();
        if (cpu_count == 0)
            cpu_count = 1;
        int32_t selected = -1;
        for (uint32_t i = 0; i < cpu_count && i < cpusetsize * 8; i++)
        {
            if (mask[i / 8] & (uint8_t)(1U << (i % 8)))
            {
                selected = (int32_t)i;
                break;
            }
        }
        if (selected < 0)
            return -22;
        cur->pinned_cpu = selected;
        return 0;
    }

    case SYSCALL_GETUID:
    case SYSCALL_GETEUID:
        return sched_current_task() ? sched_current_task()->uid : 0;
    case SYSCALL_GETGID:
    case SYSCALL_GETEGID:
        return sched_current_task() ? sched_current_task()->gid : 0;

    case SYSCALL_STAT:
    {
        const char *path = (const char *)arg1;
        stat_t *st = (stat_t *)arg2;
        if (!path || !st)
            return -22;
        if ((!sched_current_task() || !sched_current_task()->uid) && unix_sock_path_exists(path))
        {
            memset(st, 0, sizeof(*st));
            st->st_mode = 0140666;
            st->st_nlink = 1;
            st->st_blksize = 512;
            return 0;
        }
        fd_entry_t tmp;
        memset(&tmp, 0, sizeof(tmp));
        int is_dir = 0;
        if (vfs_open_entry(path, 0, &tmp) < 0)
        {
            if (vfs_opendir_entry(path, &tmp) < 0)
                return -2;
            is_dir = 1;
        }
        int is_dev = !is_dir && tmp.type == FD_DEV;
        uint32_t sz = (is_dir || is_dev) ? 0 : vfs_size_entry(&tmp);
        int64_t mt = (is_dir || is_dev) ? 0 : vfs_mtime_entry(&tmp);
        uint32_t st_ino_v = 0;
        uint32_t st_dev_v = 0;
        if (is_dir && tmp.dir)
        {
            st_ino_v = tmp.dir->ino;
            st_dev_v = tmp.dir->devid;
        }
        else if (is_dev)
            st_ino_v = (uint32_t)(uintptr_t)tmp.dev_ops;
        else if (tmp.type == FD_FILE && tmp.file)
        {
            st_ino_v = tmp.file->ino;
            st_dev_v = tmp.file->devid;
        }
        if (is_dir)
            vfs_closedir_entry(&tmp);
        else
            vfs_close_entry(&tmp);

        memset(st, 0, sizeof(*st));
        st->st_mode = is_dev ? 0020666 : (is_dir ? 0040755 : 0100644);
        st->st_ino = st_ino_v;
        st->st_dev = st_dev_v;
        st->st_nlink = 1;
        st->st_size = sz;
        st->st_blksize = 512;
        st->st_blocks = (sz + 511) / 512;
        st->st_atime = mt;
        st->st_mtime = mt;
        st->st_ctime = mt;
        return 0;
    }

    case SYSCALL_FSTAT:
    {
        int fd = (int)arg1;
        stat_t *st = (stat_t *)arg2;
        if (!st)
            return -22;
        memset(st, 0, sizeof(*st));
        if (fd == 0 || fd == 1 || fd == 2)
        {
            st->st_mode = 0020666;
            st->st_nlink = 1;
            st->st_blksize = 512;
            return 0;
        }
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        if (fd < 3 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used)
            return -9;
        if (e->type == FD_DEV)
        {
            st->st_mode = 0020666;
            st->st_ino = (uint32_t)(uintptr_t)e->dev_ops;
            st->st_nlink = 1;
            st->st_blksize = 512;
            return 0;
        }
        if (e->type == FD_PTY_MASTER || e->type == FD_PTY_SLAVE ||
            e->type == FD_PIPE_READ || e->type == FD_PIPE_WRITE ||
            e->type == FD_DEV || e->type == FD_STDIO)
        {
            st->st_mode = 0020666;
            st->st_nlink = 1;
            st->st_blksize = 512;
            return 0;
        }
        if (e->type == FD_UNIX_SOCK)
        {
            st->st_mode = 0140666;
            st->st_nlink = 1;
            st->st_blksize = 512;
            return 0;
        }
        if (e->type == FD_DIR)
        {
            st->st_mode = 0040755;
            if (e->dir)
            {
                st->st_ino = e->dir->ino;
                st->st_dev = e->dir->devid;
            }
            st->st_nlink = 1;
            st->st_blksize = 512;
            return 0;
        }
        if (e->type != FD_FILE)
            return -9;
        uint32_t sz = vfs_size_entry(e);
        int64_t mt = vfs_mtime_entry(e);
        st->st_mode = 0100644;
        if (e->file)
        {
            st->st_ino = e->file->ino;
            st->st_dev = e->file->devid;
        }
        st->st_nlink = 1;
        st->st_size = sz;
        st->st_blksize = 512;
        st->st_blocks = (sz + 511) / 512;
        st->st_atime = mt;
        st->st_mtime = mt;
        st->st_ctime = mt;
        return 0;
    }

    case SYSCALL_CHDIR:
    {
        const char *path = (const char *)arg1;
        if (!path)
            return -22;
        if (vfs_chdir(path) == 0)
            return 0;
        return vfs_stat(path) < 0 ? -2 : -20;
    }

    case SYSCALL_GETCWD:
    {
        char *buffer = (char *)arg1;
        size_t size = (size_t)arg2;
        if (!buffer || size == 0)
            return -22;
        vfs_getcwd(buffer, size);
        return 0;
    }

    case SYSCALL_MKDIR:
    {
        const char *path = (const char *)arg1;
        if (!path)
            return -22;
        if (vfs_mkdir(path) == 0)
            return 0;
        return vfs_stat(path) == 0 ? -17 : -2;
    }

    case SYSCALL_RMDIR:
    {
        const char *path = (const char *)arg1;
        if (!path)
            return -22;
        if (vfs_rmdir(path) == 0)
            return 0;
        if (vfs_stat(path) < 0)
            return -2;
        fd_entry_t tmp;
        memset(&tmp, 0, sizeof(tmp));
        if (vfs_open_entry(path, 0, &tmp) == 0)
        {
            vfs_close_entry(&tmp);
            return -20;
        }
        return -39;
    }

    case SYSCALL_BRK:
    {
        uint64_t new_brk = arg1;
        task_t *current = sched_current_task();
        if (!current || !current->pml4)
            return -1;

        if (new_brk < USER_HEAP_START)
            return -1;

        uint64_t old_brk = task_vm_owner(current)->heap_brk;

        if (new_brk > task_vm_owner(current)->heap_brk)
        {
            uint64_t start = (task_vm_owner(current)->heap_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            uint64_t end = (new_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            uint64_t rollback_end = start;

            for (uint64_t virt = start; virt < end; virt += PAGE_SIZE)
            {
                uint64_t phys = alloc_page();
                if (!phys)
                {
                    user_unmap_range(current, start, (size_t)((rollback_end - start) / PAGE_SIZE));
                    return -1;
                }
                if (map_user_page_checked(current->pml4, virt, phys, PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER) < 0)
                {
                    free_page(phys);
                    user_unmap_range(current, start, (size_t)((rollback_end - start) / PAGE_SIZE));
                    return -1;
                }
                rollback_end = virt + PAGE_SIZE;
            }
        }
        else if (new_brk < task_vm_owner(current)->heap_brk)
        {
            uint64_t start = (new_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            uint64_t end = (task_vm_owner(current)->heap_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            if (end > start)
                user_unmap_range(current, start, (size_t)((end - start) / PAGE_SIZE));
        }

        task_vm_owner(current)->heap_brk = new_brk;
        return old_brk;
    }

    case SYSCALL_SBRK:
    {
        int64_t increment = (int64_t)arg1;
        task_t *current = sched_current_task();
        if (!current || !current->pml4)
            return -1;

        uint64_t old_brk = task_vm_owner(current)->heap_brk;
        uint64_t new_brk = task_vm_owner(current)->heap_brk + increment;

        if (new_brk < USER_HEAP_START)
            return -1;

        if (increment > 0)
        {
            uint64_t start = (task_vm_owner(current)->heap_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            uint64_t end = (new_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            uint64_t rollback_end = start;

            for (uint64_t virt = start; virt < end; virt += PAGE_SIZE)
            {
                uint64_t phys = alloc_page();
                if (!phys)
                {
                    user_unmap_range(current, start, (size_t)((rollback_end - start) / PAGE_SIZE));
                    return -1;
                }
                if (map_user_page_checked(current->pml4, virt, phys, PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER) < 0)
                {
                    free_page(phys);
                    user_unmap_range(current, start, (size_t)((rollback_end - start) / PAGE_SIZE));
                    return -1;
                }
                rollback_end = virt + PAGE_SIZE;
            }
        }
        else if (increment < 0)
        {
            uint64_t start = (new_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            uint64_t end = (task_vm_owner(current)->heap_brk + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
            if (end > start)
                user_unmap_range(current, start, (size_t)((end - start) / PAGE_SIZE));
        }

        task_vm_owner(current)->heap_brk = new_brk;
        return old_brk;
    }

    case SYSCALL_MMAP:
    {
        void *addr = (void *)arg1;
        size_t length = (size_t)arg2;
        int prot = (int)arg3;
        int flags = (int)arg4;

        task_t *current = sched_current_task();
        if (!current || !current->pml4 || length == 0)
            return -22;
        if (length > USER_MMAP_END - USER_MMAP_START)
            return -12;

        size_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t size = (uint64_t)pages * PAGE_SIZE;
        uint64_t virt_start = 0;
        uint64_t page_flags = user_page_flags_from_prot(prot);

        if (flags & 0x10)
        {
            if (!addr || ((uint64_t)addr & (PAGE_SIZE - 1)))
                return -22;
            virt_start = (uint64_t)addr;
            if (virt_start < USER_MMAP_START || virt_start >= USER_MMAP_END ||
                size > USER_MMAP_END - virt_start)
                return -22;
            user_unmap_range(current, virt_start, pages);
        }
        else
        {
            if (size > get_free_memory())
                return -12;
            virt_start = user_find_mmap_range(current, (uint64_t)addr, pages);
            if (!virt_start)
                return -12;
        }

        size_t mapped_pages = 0;
        for (size_t i = 0; i < pages; i++)
        {
            uint64_t virt = virt_start + (i * PAGE_SIZE);
            uint64_t phys = alloc_page();
            if (!phys)
            {
                user_unmap_range(current, virt_start, mapped_pages);
                return -12;
            }
            memset((void *)(phys + KERNEL_VIRT_OFFSET), 0, PAGE_SIZE);
            if (map_user_page_checked(current->pml4, virt, phys, page_flags) < 0)
            {
                free_page(phys);
                user_unmap_range(current, virt_start, mapped_pages);
                return -12;
            }
            mapped_pages++;
        }

        if (!(flags & 0x10))
            task_vm_owner(current)->mmap_base = virt_start + (uint64_t)pages * PAGE_SIZE;
        return virt_start;
    }

    case SYSCALL_MUNMAP:
    {
        void *addr = (void *)arg1;
        size_t length = (size_t)arg2;

        task_t *current = sched_current_task();
        if (!current || !current->pml4)
            return -1;

        uint64_t virt_start = (uint64_t)addr;
        if ((virt_start & (PAGE_SIZE - 1)) || virt_start < USER_MMAP_START ||
            virt_start >= USER_MMAP_END || length == 0 ||
            length > USER_MMAP_END - virt_start)
            return -22;

        size_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
        user_unmap_range(current, virt_start, pages);
        task_t *owner = task_vm_owner(current);
        if (virt_start < owner->mmap_base)
            owner->mmap_base = virt_start;
        return 0;
    }

    case SYSCALL_MPROTECT:
    {
        void *addr = (void *)arg1;
        size_t length = (size_t)arg2;
        int prot = (int)arg3;

        task_t *current = sched_current_task();
        if (!current || !current->pml4 || ((uint64_t)addr & (PAGE_SIZE - 1)) || length == 0)
            return -1;

        size_t pages = (length + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t page_flags = user_page_flags_from_prot(prot);

        for (size_t i = 0; i < pages; i++)
        {
            if (protect_page(current->pml4, (uint64_t)addr + i * PAGE_SIZE, page_flags) < 0)
                return -1;
        }

        return 0;
    }

    case SYSCALL_GETTIMEOFDAY:
    {
        timeval_t *tv = (timeval_t *)arg1;
        int32_t *tz = (int32_t *)arg2;
        if (tv)
        {
            uint64_t sec;
            uint32_t nsec;
            wall_clock_now(&sec, &nsec);
            tv->tv_sec = (int64_t)sec;
            tv->tv_usec = (int64_t)(nsec / 1000U);
        }
        if (tz)
        {
            tz[0] = 0;
            tz[1] = 0;
        }
        return 0;
    }

    case SYSCALL_CLOCK_GETTIME:
    {
        int clk_id = (int)arg1;
        timespec_t *tp = (timespec_t *)arg2;
        if (!tp)
            return -14;
        if (clk_id < 0 || clk_id > 11)
            return -22;

        if (clk_id == 0 || clk_id == 5 || clk_id == 11)
        {
            uint64_t sec;
            uint32_t nsec;
            wall_clock_now(&sec, &nsec);
            tp->tv_sec = (int64_t)sec;
            tp->tv_nsec = (int64_t)nsec;
        }
        else
        {
            uint64_t ns = hpet_monotonic_ns();
            tp->tv_sec = ns / 1000000000ULL;
            tp->tv_nsec = ns % 1000000000ULL;
        }
        return 0;
    }

    case SYSCALL_NANOSLEEP:
    {
        const timespec_t *req = (const timespec_t *)arg1;
        if (!req)
            return -1;

        uint64_t ms64 = (uint64_t)req->tv_sec * 1000ULL + (uint64_t)req->tv_nsec / 1000000ULL;
        if (ms64 == 0 && (req->tv_sec > 0 || req->tv_nsec > 0))
            ms64 = 1;
        if (ms64 > 0xFFFFFFFFULL)
            ms64 = 0xFFFFFFFFULL;
        sched_sleep_ms((uint32_t)ms64);
        return 0;
    }

    case SYSCALL_SLEEP:
    {
        uint32_t ms = (uint32_t)arg1;
        sched_sleep_ms(ms);
        return 0;
    }

    case SYSCALL_SOCKET_CREATE:
    {
        const char *name = (const char *)arg1;
        if (!name)
            return -1;
        return socket_create(name);
    }

    case SYSCALL_SOCKET_OPEN:
    {
        const char *name = (const char *)arg1;
        socket_file_t **file = (socket_file_t **)arg2;
        if (!name || !file)
            return -1;
        return socket_open(name, file);
    }

    case SYSCALL_SOCKET_READ:
    {
        socket_file_t *file = (socket_file_t *)arg1;
        void *buffer = (void *)arg2;
        uint32_t size = (uint32_t)arg3;
        uint32_t *bytes_read = (uint32_t *)arg4;
        if (!file || !buffer)
            return -1;
        return socket_read(file, buffer, size, bytes_read);
    }

    case SYSCALL_SOCKET_WRITE:
    {
        socket_file_t *file = (socket_file_t *)arg1;
        const void *buffer = (const void *)arg2;
        uint32_t size = (uint32_t)arg3;
        if (!file || !buffer)
            return -1;
        return socket_write(file, buffer, size);
    }

    case SYSCALL_SOCKET_CLOSE:
    {
        socket_file_t *file = (socket_file_t *)arg1;
        if (!file)
            return -1;
        return socket_close(file);
    }

    case SYSCALL_SOCKET_DELETE:
    {
        const char *name = (const char *)arg1;
        if (!name)
            return -1;
        return socket_delete(name);
    }

    case SYSCALL_SOCKET_EXISTS:
    {
        const char *name = (const char *)arg1;
        if (!name)
            return -1;
        return socket_exists(name) ? 1 : 0;
    }

    case SYSCALL_SOCKET_AVAILABLE:
    {
        socket_file_t *file = (socket_file_t *)arg1;
        if (!file)
            return -1;
        return socket_available(file);
    }

    case SYSCALL_UNAME:
    {
        utsname_t *buf = (utsname_t *)arg1;
        if (!buf)
            return -1;

        memset(buf, 0, sizeof(*buf));
        strncpy(buf->sysname, KESHOS_NAME, sizeof(buf->sysname) - 1);
        strncpy(buf->nodename, KESHOS_HOSTNAME, sizeof(buf->nodename) - 1);
        strncpy(buf->release, KESHOS_RELEASE, sizeof(buf->release) - 1);
        strncpy(buf->version, KESHOS_BUILD_VERSION, sizeof(buf->version) - 1);
        strncpy(buf->machine, "x86_64", sizeof(buf->machine) - 1);

        return 0;
    }

    case SYSCALL_LOG:
    {
        const char *msg = (const char *)arg1;
        uint32_t level = (uint32_t)arg2;
        uint32_t visibility = (uint32_t)arg3;
        if (!msg || level > 4)
            return -1;
        log("%s", level, visibility, msg);
        return 0;
    }

    case SYSCALL_SHUTDOWN:
    {
        shutdown();
        for (;;)
        {
            __asm__ __volatile__("sti; hlt; cli");
        }
    }

    case SYSCALL_REBOOT:
    {
        AcpiReboot();
        for (;;)
        {
            __asm__ __volatile__("cli; hlt");
        }
    }

    case SYSCALL_DISPLAY_INFO:
    {
        fb_info_t *info = (fb_info_t *)arg1;
        if (!info)
            return -22;
        memset(info, 0, sizeof(*info));
        info->width = framebuffer_width;
        info->height = framebuffer_height;
        info->bpp = framebuffer_bpp;
        info->pitch = framebuffer_pitch;
        return 0;
    }

    case SYSCALL_GET_FRAMEBUFFER:
    {
        fb_info_t *info = (fb_info_t *)arg1;
        if (!info)
            return -1;

        task_t *current = sched_current_task();
        if (!current || !current->pml4)
            return -1;
        uint64_t fb_phys = virt_to_phys(get_kernel_pml4(), (uint64_t)framebuffer_addr);
        if (!fb_phys)
            return -1;

        uint64_t fb_size = framebuffer_pitch * framebuffer_height;
        size_t pages = (fb_size + PAGE_SIZE - 1) / PAGE_SIZE;

        uint64_t user_fb_vaddr = 0x0000600000000000ULL;

        for (size_t i = 0; i < pages; i++)
        {
            uint64_t virt = user_fb_vaddr + i * PAGE_SIZE;
            uint64_t phys = fb_phys + i * PAGE_SIZE;
            map_page(current->pml4, virt, phys, PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER);
        }

        info->addr = user_fb_vaddr;
        info->width = framebuffer_width;
        info->height = framebuffer_height;
        info->bpp = framebuffer_bpp;
        info->pitch = framebuffer_pitch;

        return 0;
    }

    case SYSCALL_FB_CLAIM:
    {
        task_t *current = sched_current_task();
        if (!current)
            return -1;
        ft_claim(current->pid);
        return 0;
    }

    case SYSCALL_GREETER_CLAIM:
    {
        task_t *current = sched_current_task();
        if (!current || strcmp(current->name, "/bin/harp") || !sched_is_boot_child(current))
            return -1;
        ft_claim(current->pid);
        return 0;
    }

    case SYSCALL_IS_FOCUSED:
    {
        return 1;
    }

    case SYSCALL_KILL:
    {
        int64_t spid = (int64_t)arg1;
        int sig = (int)arg2;
        if (sig < 0 || sig >= NSIG)
            return (uint64_t)(int64_t)-22;
        task_t *kc = sched_current_task();
        if (spid > 0)
        {
            if (sig == 0)
            {
                uint64_t kpg, ksid;
                return sched_getpgid((uint64_t)spid, &kpg, &ksid) == 0 ? 0 : (uint64_t)(int64_t)-3;
            }
            return sched_signal((uint64_t)spid, sig) == 0 ? 0 : (uint64_t)(int64_t)-3;
        }
        if (spid == -1)
            return (uint64_t)(int64_t)-1;
        uint64_t kpgrp = spid == 0 ? (kc ? kc->pgid : 0) : (uint64_t)(-spid);
        if (sig == 0)
            return 0;
        return sched_signal_pgrp(kpgrp, sig) > 0 ? 0 : (uint64_t)(int64_t)-3;
    }

    case SYSCALL_SETPGID:
        return (uint64_t)(int64_t)sched_setpgid(arg1, arg2);

    case SYSCALL_GETPGID:
    {
        uint64_t gpg = 0, gsid = 0;
        int gr = sched_getpgid(arg1, &gpg, &gsid);
        return gr == 0 ? gpg : (uint64_t)(int64_t)gr;
    }

    case SYSCALL_GETSID:
    {
        uint64_t gpg = 0, gsid = 0;
        int gr = sched_getpgid(arg1, &gpg, &gsid);
        return gr == 0 ? gsid : (uint64_t)(int64_t)gr;
    }

    case SYSCALL_SETSID:
        return (uint64_t)sched_setsid();

    case SYSCALL_WAIT_PID:
    {
        int64_t pid = (int64_t)arg1;
        int *wstatus = (int *)arg2;
        int options = (int)arg3;
        return sched_wait_pid(pid, wstatus, options);
    }

    case SYSCALL_ACCOUNT_HOME:
    {
        task_t *task = sched_current_task();
        if (!task->uid || !task->account_home[0])
            return -2;
        size_t bytes = strlen(task->account_home) + 1;
        if (arg2 < bytes)
            return -34;
        if (!account_user_buffer(task, arg1, bytes, 1))
            return -14;
        memcpy((void *)arg1, task->account_home, bytes);
        return 0;
    }

    case SYSCALL_GET_ENTROPY:
    {
        uint8_t entropy[256];
        if (arg2 > sizeof(entropy))
            return -5;
        if (!arg2)
            return 0;
        if (!account_user_buffer(sched_current_task(), arg1, arg2, 1))
            return -14;
        int result = kernel_entropy(entropy, arg2);
        if (!result)
            memcpy((void *)arg1, entropy, arg2);
        return result;
    }

    case SYSCALL_HARDWARE_INFO:
    {
        task_t *task = sched_current_task();
        if (!task || !account_user_buffer(task, arg3, sizeof(hardware_info_t), 1))
            return -14;
        hardware_info_t info = {0};
        if (arg2 > 65535)
            return -22;
        switch (arg1)
        {
        case HARDWARE_SUMMARY:
            info.summary.cores = smp_cpu_count();
            info.summary.acpi = AcpiIsEnabled();
            info.summary.usb_controllers = usb_controller_count();
            info.summary.usb_disks = usb_storage_count();
            break;
        case HARDWARE_PCI:
        {
            pci_device_t *device = pci_first_device();
            for (uint64_t index = 0; device && index < arg2; ++index)
                device = pci_next_device(device);
            if (!device)
                return -2;
            info.pci.vendor = device->vendor_id;
            info.pci.device = device->device_id;
            info.pci.bus = device->bus;
            info.pci.slot = device->slot;
            info.pci.function = device->func;
            info.pci.class_code = device->class_code;
            info.pci.subclass = device->subclass;
            info.pci.interface = device->prog_if;
            if (device->driver)
                strncpy(info.driver, device->driver, sizeof(info.driver) - 1);
            break;
        }
        case HARDWARE_DISK:
        {
            if (arg2 >= BLOCK_DISK_COUNT || (!block_exists(arg2) && !block_is_atapi(arg2)))
                return -2;
            if (block_is_atapi(arg2))
                strcpy(info.driver, "IDE / ATAPI");
            else
            {
                info.disk.sectors = block_sectors(arg2);
                char model[64];
                block_name(arg2, model);
                strncpy(info.driver, model, sizeof(info.driver) - 1);
            }
            info.disk.volume = vfs_drive_vol(arg2);
            break;
        }
        case HARDWARE_MODE:
            if (vga_available_mode(arg2, &info.mode.width, &info.mode.height, &info.mode.depth))
                return -2;
            break;
        default:
            return -22;
        }
        memcpy((void *)arg3, &info, sizeof(info));
        return 0;
    }

    case SYSCALL_NETWORK_INFO:
    {
        if (!account_user_buffer(sched_current_task(), arg1, sizeof(zen_network_info_t), 1))
            return -14;
        zen_network_info_t info;
        net_get_info(&info);
        memcpy((void *)arg1, &info, sizeof(info));
        return 0;
    }

    case SYSCALL_PROCESS_INFO:
    {
        zen_process_info_t infos[8];
        if (!arg2 || arg2 > 8 || arg3 > UINT32_MAX)
            return -22;
        if (!account_user_buffer(sched_current_task(), arg1, arg2 * sizeof(*infos), 1))
            return -14;
        uint32_t count = sched_process_info(infos, (uint32_t)arg2, (uint32_t)arg3);
        memcpy((void *)arg1, infos, count * sizeof(*infos));
        return count;
    }

    case SYSCALL_LIST_TASKS:
    {
        task_info_t *infos = (task_info_t *)arg1;
        uint32_t max_count = (uint32_t)arg2;
        return sched_list_tasks(infos, max_count);
    }

    case SYSCALL_FORK:
    {
        return (uint64_t)sched_fork(frame_ptr);
    }

    case SYSCALL_PIPE:
    {
        int *pipefd = (int *)arg1;
        if (!pipefd)
            return -1;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int rfd = fd_alloc(cur->fd_table);
        if (rfd < 0)
            return -1;
        cur->fd_table->entries[rfd].used = 1;
        int wfd = fd_alloc(cur->fd_table);
        if (wfd < 0)
        {
            cur->fd_table->entries[rfd].used = 0;
            return -1;
        }
        pipe_buf_t *pb = (pipe_buf_t *)kmalloc(sizeof(pipe_buf_t));
        if (!pb)
        {
            cur->fd_table->entries[rfd].used = 0;
            cur->fd_table->entries[wfd].used = 0;
            return -1;
        }
        memset(pb, 0, sizeof(pipe_buf_t));
        spinlock_init(&pb->lock);
        pb->readers = 1;
        pb->writers = 1;
        pb->refcount = 2;
        fd_entry_t *re = &cur->fd_table->entries[rfd];
        fd_entry_t *we = &cur->fd_table->entries[wfd];
        memset(re, 0, sizeof(fd_entry_t));
        memset(we, 0, sizeof(fd_entry_t));
        re->type = FD_PIPE_READ;
        re->used = 1;
        re->pipe = pb;
        we->type = FD_PIPE_WRITE;
        we->used = 1;
        we->pipe = pb;
        pipefd[0] = rfd;
        pipefd[1] = wfd;
        return 0;
    }

    case SYSCALL_DUP:
        return duplicate_fd(sched_current_task(), (int)arg1, (int)arg2, 0);

    case SYSCALL_DUP2:
    {
        int oldfd = (int)arg1;
        int newfd = (int)arg2;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        if (oldfd < 0 || oldfd >= TASK_MAX_FDS)
            return -9;
        if (newfd < 0 || newfd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *src = &cur->fd_table->entries[oldfd];
        if (!src->used && oldfd >= 3)
            return -9;
        if (oldfd == newfd)
            return newfd;
        fd_entry_t *dst = &cur->fd_table->entries[newfd];
        if (dst->used)
            fd_close(cur->fd_table, newfd);
        if (!src->used)
        {
            memset(dst, 0, sizeof(*dst));
            dst->type = FD_STDIO;
            dst->used = 1;
            dst->stdio_fd = oldfd;
        }
        else if (fd_entry_clone(dst, src, 0) < 0)
        {
            return -9;
        }
        return newfd;
    }

    case SYSCALL_OPENDIR:
    {
        const char *path = (const char *)arg1;
        if (!path)
            return -22;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        if (vfs_stat(path) < 0)
            return -2;
        int fd = fd_alloc(cur->fd_table);
        if (fd < 0)
            return -24;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (vfs_opendir_entry(path, e) < 0)
            return -20;
        return fd;
    }

    case SYSCALL_READDIR:
    {
        int fd = (int)arg1;
        zen_dirent_t *dent = (zen_dirent_t *)arg2;
        if (!dent)
            return -22;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        if (fd < 3 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_DIR)
            return -20;
        int is_dir = 0;
        int ret = vfs_readdir_entry(e, dent->d_name, &is_dir);
        if (ret <= 0)
            return ret;
        dent->d_ino = 1;
        dent->d_type = is_dir ? 4 : 8;
        return 1;
    }

    case SYSCALL_CLOSEDIR:
    {
        int fd = (int)arg1;
        if (fd < 3 || fd >= TASK_MAX_FDS)
            return -9;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_DIR)
            return -20;
        vfs_closedir_entry(e);
        memset(e, 0, sizeof(fd_entry_t));
        return 0;
    }

    case SYSCALL_SIGACTION:
    {
        int sig = (int)arg1;
        zen_sigaction_t *act = (zen_sigaction_t *)arg2;
        zen_sigaction_t *oldact = (zen_sigaction_t *)arg3;
        if (sig <= 0 || sig >= NSIG)
            return -1;
        if (sig == SIGKILL || sig == SIGSTOP)
            return -1;
        task_t *cur = sched_current_task();
        if (!cur)
            return -1;
        if (oldact)
        {
            if (!user_range_mapped(cur, (uint64_t)oldact, sizeof(*oldact)))
                return -14;
            *oldact = cur->sighandlers[sig];
        }
        if (act)
        {
            if (!user_range_mapped(cur, (uint64_t)act, sizeof(*act)))
                return -14;
            zen_sigaction_t na = *act;
            na.mask &= ~((1ull << SIGKILL) | (1ull << SIGSTOP));
            cur->sighandlers[sig] = na;
            if (na.handler == SIG_IGN)
                cur->sig_pending &= ~(1ull << sig);
        }
        return 0;
    }

    case SYSCALL_SIGRETURN:
    {
        task_t *cur = sched_current_task();
        uint64_t *frame = (uint64_t *)frame_ptr;
        if (!cur || !frame)
            return 0;
        uint64_t S = frame[8] - 8;
        if (!user_range_mapped(cur, S, SIGFRAME_SIZE))
        {
            cur->exit_code = SIGSEGV;
            cur->state = TASK_DEAD;
            sched_yield();
            return 0;
        }
        uint64_t *sf = (uint64_t *)S;
        if (sf[7] == ASYNC_SIG_MAGIC)
        {
            if (!user_range_mapped(cur, S, ASYNC_SIGFRAME_SIZE))
            {
                cur->exit_code = SIGSEGV;
                cur->state = TASK_DEAD;
                sched_yield();
                return 0;
            }
            registers_t saved;
            memcpy(&saved, (void *)(S + ASYNC_REGS_OFF), sizeof(saved));
            if (saved.rip < USER_SPACE_START || saved.rip >= USER_SPACE_END ||
                saved.userrsp < USER_SPACE_START || saved.userrsp >= USER_SPACE_END)
            {
                cur->exit_code = SIGSEGV;
                cur->state = TASK_DEAD;
                sched_yield();
                return 0;
            }
            saved.cs = USER_CS_SEL;
            saved.ss = USER_SS_SEL;
            saved.ds = USER_SS_SEL;
            saved.rflags = (saved.rflags & 0xCD5ULL) | 0x202ULL;
            saved.int_no = 0;
            saved.err_code = 0;
            cur->sig_mask = sf[4] & ~((1ull << SIGKILL) | (1ull << SIGSTOP));
            if (cur->uid)
                fpu_restore_user_state((void *)(S + ASYNC_FPU_OFF));
            else
                fpu_restore_state((void *)(S + ASYNC_FPU_OFF));
            sig_return_iret(&saved);
        }
        uint64_t saved_rax = sf[1];
        if (sf[2] < USER_SPACE_START || sf[2] >= USER_SPACE_END ||
            sf[5] < USER_SPACE_START || sf[5] >= USER_SPACE_END)
        {
            cur->exit_code = SIGSEGV;
            cur->state = TASK_DEAD;
            sched_yield();
            return 0;
        }
        frame[7] = sf[2];
        frame[6] = (sf[3] & 0xCD5ULL) | 0x202ULL;
        cur->sig_mask = sf[4] & ~((1ull << SIGKILL) | (1ull << SIGSTOP));
        frame[8] = sf[5];
        return saved_rax;
    }

    case SYSCALL_SIGPROCMASK:
    {
        int how = (int)arg1;
        uint64_t *set = (uint64_t *)arg2;
        uint64_t *oldset = (uint64_t *)arg3;
        task_t *cur = sched_current_task();
        if (!cur)
            return -1;
        if (oldset && !user_range_mapped(cur, (uint64_t)oldset, sizeof(*oldset)))
            return -14;
        if (set && !user_range_mapped(cur, (uint64_t)set, sizeof(*set)))
            return -14;
        uint64_t prev = cur->sig_mask;
        if (set)
        {
            uint64_t v = *set;
            if (how == 0)
                cur->sig_mask |= v;
            else if (how == 1)
                cur->sig_mask &= ~v;
            else if (how == 2)
                cur->sig_mask = v;
            else
                return -22;
            cur->sig_mask &= ~((1ull << SIGKILL) | (1ull << SIGSTOP));
        }
        if (oldset)
            *oldset = prev;
        return 0;
    }

    case SYSCALL_HALT:
    {
        sched_yield();
        return 0;
    }

    case SYSCALL_SOCKET_DOMAIN:
    {
        task_t *task = sched_current_task();
        if (!task || !task->fd_table || arg1 >= TASK_MAX_FDS || !task->fd_table->entries[arg1].used)
            return -9;
        fd_type_t type = task->fd_table->entries[arg1].type;
        return type == FD_INET_SOCK ? 2 : type == FD_UNIX_SOCK ? 1 : 0;
    }

    case SYSCALL_SOCKET:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int domain = (int)arg1;
        int type = (int)arg2;
        int protocol = (int)arg3;
        if (domain != 2 || (type & 0xF) != 1)
            return (uint64_t)(int64_t)-97;
        if (protocol != 0 && protocol != 6)
            return (uint64_t)(int64_t)-93;
        zsock_t *z = zsock_create();
        if (!z)
            return (uint64_t)(int64_t)-105;
        int fd = fd_alloc(cur->fd_table);
        if (fd < 0)
        {
            zsock_release(z);
            return (uint64_t)(int64_t)-24;
        }
        fd_entry_t *e = &cur->fd_table->entries[fd];
        e->used = 1;
        e->type = FD_INET_SOCK;
        e->cloexec = !!(type & 0x80000);
        e->isock = z;
        zsock_set_nonblock(z, !!(type & 0x800));
        return (uint64_t)(int64_t)fd;
    }

    case SYSCALL_CONNECT:
    {
        zsock_t *z = inet_sock_from_fd((int)arg1);
        zen_sockaddr_in_t *addr = (zen_sockaddr_in_t *)arg2;
        uint32_t addrlen = (uint32_t)arg3;
        if (!z)
            return (uint64_t)(int64_t)-88;
        if (!addr || addrlen < sizeof(zen_sockaddr_in_t))
            return (uint64_t)(int64_t)-22;
        if (addr->sin_family != 2)
            return (uint64_t)(int64_t)-97;
        return (uint64_t)(int64_t)zsock_connect(z, addr->sin_addr, ntohs(addr->sin_port));
    }

    case SYSCALL_SEND:
    {
        zsock_t *z = inet_sock_from_fd((int)arg1);
        const void *buf = (const void *)arg2;
        size_t len = (size_t)arg3;
        if (!z)
            return (uint64_t)(int64_t)-88;
        if (!buf)
            return (uint64_t)(int64_t)-22;
        return (uint64_t)(int64_t)zsock_send(z, buf, len);
    }

    case SYSCALL_RECV:
    {
        zsock_t *z = inet_sock_from_fd((int)arg1);
        void *buf = (void *)arg2;
        size_t len = (size_t)arg3;
        if (!z)
            return (uint64_t)(int64_t)-88;
        if (!buf)
            return (uint64_t)(int64_t)-22;
        return (uint64_t)(int64_t)zsock_recv(z, buf, len);
    }

    case SYSCALL_CLOSESOCKET:
    {
        task_t *cur = sched_current_task();
        int fd = (int)arg1;
        if (!cur || !cur->fd_table || fd < 0 || fd >= TASK_MAX_FDS)
            return (uint64_t)(int64_t)-9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_INET_SOCK)
            return (uint64_t)(int64_t)-88;
        return (uint64_t)(int64_t)fd_close(cur->fd_table, fd);
    }

    case SYSCALL_SOCK_SHUTDOWN:
    {
        zsock_t *z = inet_sock_from_fd((int)arg1);
        if (!z)
            return (uint64_t)(int64_t)-88;
        return (uint64_t)(int64_t)zsock_shutdown(z, (int)arg2);
    }

    case SYSCALL_GETSOCKOPT: case SYSCALL_SETSOCKOPT:
    {
        zsock_t *z = inet_sock_from_fd((int)arg1);
        int level = (int)arg2;
        int name = (int)arg3;
        task_t *task = sched_current_task();
        int value;
        if (!z)
            return -88;
        if (num == SYSCALL_SETSOCKOPT)
        {
            if (arg5 < sizeof(value))
                return -22;
            if (!account_user_buffer(task, arg4, sizeof(value), 0))
                return -14;
            memcpy(&value, (const void *)arg4, sizeof(value));
            return zsock_option(z, level, name, &value, 1);
        }
        if (!account_user_buffer(task, arg5, sizeof(uint32_t), 1) ||
            !account_user_buffer(task, arg4, sizeof(value), 1))
            return -14;
        uint32_t *length = (uint32_t *)arg5;
        if (*length < sizeof(value))
            return -22;
        if (level == 1 && name == 4)
            value = zsock_take_error(z);
        else if (level == 1 && name == 3)
            value = 1;
        else
        {
            int result = zsock_option(z, level, name, &value, 0);
            if (result)
                return result;
        }
        memcpy((void *)arg4, &value, sizeof(value));
        *length = sizeof(value);
        return 0;
    }

    case SYSCALL_POLL:
    {
        pollfd_t *fds = (pollfd_t *)arg1;
        size_t count = (size_t)arg2;
        int timeout = (int)arg3;
        if (!fds && count)
            return -22;
        if (count > 1024)
            return -22;

        int ready = poll_fds_once(fds, count);
        if (ready || timeout == 0)
            return ready;

        uint64_t deadline = 0;
        if (timeout > 0)
            deadline = sched_now_ticks() + ((uint64_t)timeout * SCHED_HZ + 999) / 1000;
        for (;;)
        {
            uint32_t seq = sched_io_seq();
            ready = poll_fds_once(fds, count);
            if (ready)
                return ready;
            if (timeout > 0 && sched_now_ticks() >= deadline)
                return 0;
            sched_wait_io(seq, 10);
        }
    }

    case SYSCALL_POWERINFO:
    {
        acpi_power_info_t *pi = (acpi_power_info_t *)arg1;
        task_t *cur = sched_current_task();
        acpi_power_info_t tmp;
        if (!pi || !cur || !user_range_mapped(cur, (uint64_t)pi, sizeof(*pi)))
            return -14;
        AcpiGetPowerInfo(&tmp);
        if (net_is_up())
            tmp.flags |= ACPI_POWER_NET;
        memcpy(pi, &tmp, sizeof(tmp));
        return 0;
    }

    case SYSCALL_PING:
    {
        const uint8_t *ip = (const uint8_t *)arg1;
        uint32_t timeout = (uint32_t)arg2;
        if (!ip)
            return (uint64_t)(int64_t)-22;
        if (timeout > 10000)
            timeout = 10000;
        return (uint64_t)(int64_t)net_ping(ip, timeout);
    }

    case SYSCALL_GETHOSTBYNAME:
    {
        const char *hostname = (const char *)arg1;
        uint8_t *ip_out = (uint8_t *)arg2;
        if (!hostname || !ip_out)
            return -1;
        return (uint64_t)(int64_t)dns_resolve(hostname, ip_out);
    }

    case SYSCALL_FUTEX:
    {
        volatile uint32_t *uaddr = (volatile uint32_t *)(uintptr_t)arg1;
        int op = (int)arg2;
        uint32_t val = (uint32_t)arg3;

        if (op == FUTEX_WAIT)
        {
            int64_t tmo = -1;
            const timespec_t *ts = (const timespec_t *)(uintptr_t)arg4;
            if (ts)
                tmo = ts->tv_sec * 1000 + (ts->tv_nsec + 999999) / 1000000;
            return (uint64_t)(int64_t)sched_futex_wait(uaddr, val, tmo);
        }
        if (op == FUTEX_WAKE)
            return (uint64_t)sched_futex_wake(uaddr, val);
        return (uint64_t)(int64_t)-22;
    }

    case SYSCALL_PTY_OPEN:
    {

        int *slave_fd_out = (int *)(uintptr_t)arg1;
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table || !slave_fd_out)
            return (uint64_t)(int64_t)-1;

        pty_buf_t *pty = (pty_buf_t *)kmalloc(sizeof(pty_buf_t));
        if (!pty)
            return (uint64_t)(int64_t)-1;
        memset(pty, 0, sizeof(pty_buf_t));

        pty->ws_rows = 24;
        pty->ws_cols = 80;
        pty->ws_xpixel = 0;
        pty->ws_ypixel = 0;
        pty->master_open = 1;
        pty->master_refs = 1;
        pty->slave_open = 1;
        pty->slave_refs = 1;
        pty->refcount = 2;
        pty_defaults(pty);

        int mfd = fd_alloc(cur->fd_table);
        if (mfd < 0)
        {
            kfree(pty);
            return (uint64_t)(int64_t)-1;
        }
        cur->fd_table->entries[mfd].used = 1;

        int sfd = fd_alloc(cur->fd_table);
        if (sfd < 0)
        {
            cur->fd_table->entries[mfd].used = 0;
            kfree(pty);
            return (uint64_t)(int64_t)-1;
        }

        fd_entry_t *me = &cur->fd_table->entries[mfd];
        memset(me, 0, sizeof(*me));
        me->used = 1;
        me->type = FD_PTY_MASTER;
        me->pty = pty;

        fd_entry_t *se = &cur->fd_table->entries[sfd];
        memset(se, 0, sizeof(*se));
        se->used = 1;
        se->type = FD_PTY_SLAVE;
        se->pty = pty;

        *slave_fd_out = sfd;
        return (uint64_t)(unsigned int)mfd;
    }

    case SYSCALL_IOCTL:
    {
        int fd = (int)arg1;
        unsigned long req = (unsigned long)arg2;
        void *argp = (void *)(uintptr_t)arg3;

        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return (uint64_t)(int64_t)-1;

        fd_entry_t *e = NULL;
        if (fd >= 0 && fd < TASK_MAX_FDS && cur->fd_table->entries[fd].used)
            e = &cur->fd_table->entries[fd];

        if (!e)
        {
            if (fd == 0 || fd == 1 || fd == 2)
                return (uint64_t)console_ioctl_fallback(req, argp);
            return (uint64_t)(int64_t)-1;
        }

        if (e->type == FD_STDIO)
            return (uint64_t)(int64_t)tty_console_ioctl(req, argp);

        if (e->type == FD_PTY_MASTER || e->type == FD_PTY_SLAVE)
        {
            pty_buf_t *pty = e->pty;
            if ((req == ZEN_TCGETS || req == ZEN_TCSETS || req == ZEN_TCSETSW || req == ZEN_TCSETSF) && !argp)
                return (uint64_t)(int64_t)-1;
            if (req == ZEN_TCGETS)
            {
                pty_export_termios(pty, (zen_termios_t *)argp);
                return 0;
            }
            if (req == ZEN_TCSETS || req == ZEN_TCSETSW)
            {
                pty_import_termios(pty, (const zen_termios_t *)argp, 0);
                return 0;
            }
            if (req == ZEN_TCSETSF)
            {
                pty_import_termios(pty, (const zen_termios_t *)argp, 1);
                return 0;
            }
            if (req == ZEN_TIOCGWINSZ && argp)
            {
                zen_winsize_t *ws = (zen_winsize_t *)argp;
                ws->ws_row = pty->ws_rows;
                ws->ws_col = pty->ws_cols;
                ws->ws_xpixel = pty->ws_xpixel;
                ws->ws_ypixel = pty->ws_ypixel;
                return 0;
            }
            if (req == ZEN_TIOCSWINSZ && argp)
            {
                zen_winsize_t *ws = (zen_winsize_t *)argp;
                pty->ws_rows = ws->ws_row;
                pty->ws_cols = ws->ws_col;
                pty->ws_xpixel = ws->ws_xpixel;
                pty->ws_ypixel = ws->ws_ypixel;
                return 0;
            }
            if (req == ZEN_FIONREAD && argp)
            {
                int *out = (int *)argp;
                if (e->type == FD_PTY_MASTER)
                    *out = (int)pty->s2m_count;
                else if (pty->lflag & ZEN_ICANON)
                    *out = (int)pty->m2s_ready;
                else
                    *out = (int)pty->m2s_count;
                return 0;
            }
            if (req == ZEN_TIOCGPGRP)
            {
                if (!argp)
                    return (uint64_t)(int64_t)-14;
                task_t *pc = sched_current_task();
                *(int *)argp = pty->pgrp > 0 ? (int)pty->pgrp : (pc ? (int)pc->pgid : 0);
                return 0;
            }
            if (req == ZEN_TIOCSPGRP)
            {
                if (!argp)
                    return (uint64_t)(int64_t)-14;
                if (*(int *)argp <= 0)
                    return (uint64_t)(int64_t)-22;
                pty->pgrp = *(int *)argp;
                return 0;
            }
            if (req == ZEN_TIOCSCTTY)
            {
                task_t *pc = sched_current_task();
                if (pty->pgrp <= 0 && pc)
                    pty->pgrp = (int32_t)pc->pgid;
                return 0;
            }
            if (req == ZEN_TIOCGSID)
            {
                if (!argp)
                    return (uint64_t)(int64_t)-14;
                task_t *pc = sched_current_task();
                *(int *)argp = pc ? (int)pc->sid : 0;
                return 0;
            }
            if (req == ZEN_TCFLSH)
            {
                int q = (int)(uintptr_t)argp;
                if (q == 0 || q == 2)
                {
                    zen_termios_t cur;
                    pty_export_termios(pty, &cur);
                    pty_import_termios(pty, &cur, 1);
                }
                return 0;
            }
            if (req == ZEN_TIOCSPTYGID || req == ZEN_TIOCNOTTY || req == ZEN_TCSBRK ||
                req == ZEN_TCXONC || req == ZEN_TIOCEXCL || req == ZEN_TIOCNXCL ||
                req == ZEN_FIONBIO)
                return 0;
            if (req == ZEN_TIOCOUTQ || req == ZEN_TIOCGETD)
            {
                if (argp)
                    *(int *)argp = 0;
                return 0;
            }
            return 0;
        }
        if (e->type == FD_DEV)
        {
            struct dev_entry *d = e->dev_ops;
            if (!d || !d->ioctl)
                return (uint64_t)(int64_t)-1;
            return (uint64_t)(int64_t)d->ioctl(req, argp);
        }
        if (e->type == FD_INET_SOCK)
        {
            if (req == ZEN_FIONBIO && argp)
            {
                zsock_set_nonblock(e->isock, *(int *)argp != 0);
                return 0;
            }
            if (req == ZEN_FIONREAD && argp)
            {
                *(int *)argp = zsock_rx_avail(e->isock);
                return 0;
            }
            return (uint64_t)(int64_t)-25;
        }
        if (req == ZEN_FIONREAD || req == ZEN_FIONBIO)
            return 0;
        return (uint64_t)(int64_t)-25;
    }

    case SYSCALL_SHM_CREATE:
    {
        const char *name = (const char *)arg1;
        size_t size = (size_t)arg2;
        shm_info_t *info = (shm_info_t *)arg3;
        if (!name || size == 0 || !info)
            return -1;

        for (int i = 0; i < SHM_MAX; i++)
            if (shm_table[i].in_use && strcmp(shm_table[i].name, name) == 0)
                return -1;

        int slot = -1;
        for (int i = 0; i < SHM_MAX; i++)
            if (!shm_table[i].in_use)
            {
                slot = i;
                break;
            }
        if (slot < 0)
            return -1;

        size_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
        uint64_t phys = alloc_pages(pages);
        if (!phys)
            return -1;

        task_t *current = sched_current_task();
        if (!current || !current->pml4)
        {
            free_pages(phys, pages);
            return -1;
        }

        uint64_t virt = SHM_VIRT_BASE + (uint64_t)slot * 0x10000000ULL;
        for (size_t i = 0; i < pages; i++)
        {
            if (map_user_page_checked(current->pml4, virt + i * PAGE_SIZE, phys + i * PAGE_SIZE,
                                      PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER) < 0)
            {
                user_unmap_range(current, virt, i);
                free_pages(phys, pages);
                return -1;
            }
        }

        strncpy(shm_table[slot].name, name, SHM_NAME_MAX - 1);
        shm_table[slot].name[SHM_NAME_MAX - 1] = '\0';
        shm_table[slot].phys = phys;
        shm_table[slot].pages = pages;
        shm_table[slot].refs = 1;
        shm_table[slot].in_use = true;

        info->addr = virt;
        info->size = pages * PAGE_SIZE;
        return 0;
    }

    case SYSCALL_SHM_OPEN:
    {
        const char *name = (const char *)arg1;
        shm_info_t *info = (shm_info_t *)arg2;
        if (!name || !info)
            return -1;

        int slot = -1;
        for (int i = 0; i < SHM_MAX; i++)
            if (shm_table[i].in_use && strcmp(shm_table[i].name, name) == 0)
            {
                slot = i;
                break;
            }
        if (slot < 0)
            return -1;

        task_t *current = sched_current_task();
        if (!current || !current->pml4)
            return -1;

        uint64_t virt = SHM_VIRT_BASE + (uint64_t)slot * 0x10000000ULL;
        for (size_t i = 0; i < shm_table[slot].pages; i++)
            map_page(current->pml4, virt + i * PAGE_SIZE,
                     shm_table[slot].phys + i * PAGE_SIZE,
                     PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER);

        shm_table[slot].refs++;
        info->addr = virt;
        info->size = shm_table[slot].pages * PAGE_SIZE;
        return 0;
    }

    case SYSCALL_SHM_CLOSE:
    {
        const char *name = (const char *)arg1;
        if (!name)
            return -1;

        for (int i = 0; i < SHM_MAX; i++)
        {
            if (shm_table[i].in_use && strcmp(shm_table[i].name, name) == 0)
            {
                task_t *current = sched_current_task();
                if (!current || !current->pml4)
                    return -1;

                uint64_t virt = SHM_VIRT_BASE + (uint64_t)i * 0x10000000ULL;
                for (size_t p = 0; p < shm_table[i].pages; p++)
                    unmap_page(current->pml4, virt + p * PAGE_SIZE);

                if (shm_table[i].refs > 0)
                    shm_table[i].refs--;

                if (shm_table[i].refs == 0)
                {
                    free_pages(shm_table[i].phys, shm_table[i].pages);
                    memset(&shm_table[i], 0, sizeof(shm_table[i]));
                }
                return 0;
            }
        }
        return -1;
    }

    case SYSCALL_SET_FOCUS:
    {
        (void)arg1;
        return 0;
    }

    case SYSCALL_ARCH_PRCTL:
    {
        task_t *current = sched_current_task();
        if (!current || current->is_kernel_task)
            return -38;

        switch (arg1)
        {
        case ARCH_SET_FS:
            current->user_fs_base = arg2;
            write_msr64(MSR_FS_BASE, arg2);
            return 0;
        case ARCH_GET_FS:
            return write_user_u64(current, arg2, current->user_fs_base);
        case ARCH_SET_GS:
            current->user_gs_base = arg2;
            write_msr64(MSR_GS_BASE, arg2);
            return 0;
        case ARCH_GET_GS:
            return write_user_u64(current, arg2, current->user_gs_base);
        default:
            return -22;
        }
    }

    case SYSCALL_UNIX_SOCKET:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int domain = (int)arg1;
        int type = (int)arg2;
        int base_type = type & 0xF;
        int nonblock = !!(type & UNIX_SOCK_NONBLOCK);
        int cloexec = !!(type & UNIX_SOCK_CLOEXEC);
        if (domain != UNIX_AF_LOCAL)
            return -97;
        if (base_type != UNIX_SOCK_STREAM && base_type != UNIX_SOCK_DGRAM)
            return -93;
        unix_sock_t *s = unix_sock_alloc();
        if (!s)
            return -12;
        int fd = fd_alloc(cur->fd_table);
        if (fd < 0)
        {
            unix_sock_free(s);
            return -24;
        }
        fd_entry_t *e = &cur->fd_table->entries[fd];
        e->used = 1;
        e->type = FD_UNIX_SOCK;
        e->cloexec = cloexec;
        e->usock = s;
        s->domain = domain;
        s->type = base_type;
        unix_sock_set_nonblock(s, nonblock);
        return fd;
    }

    case SYSCALL_UNIX_BIND:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        const sa_un_t *addr = (const sa_un_t *)arg2;
        char path[UNIX_PATH_MAX];
        if (!addr)
            return -22;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (e->used && e->type == FD_INET_SOCK)
        {
            if (arg3 < sizeof(zen_sockaddr_in_t))
                return -22;
            if (!account_user_buffer(cur, arg2, sizeof(zen_sockaddr_in_t), 0))
                return -14;
            zen_sockaddr_in_t in;
            memcpy(&in, (const void *)arg2, sizeof(in));
            if (in.sin_family != 2)
                return -97;
            return zsock_bind(e->isock, in.sin_addr, ntohs(in.sin_port));
        }
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        int r = unix_sock_copy_user_path(cur, addr, path, sizeof(path));
        if (r < 0)
            return r;
        return unix_sock_bind(e->usock, path) < 0 ? -98 : 0;
    }

    case SYSCALL_UNIX_LISTEN:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        int backlog = (int)arg2;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (e->used && e->type == FD_INET_SOCK)
            return zsock_listen(e->isock, backlog);
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        return unix_sock_listen(e->usock, backlog) < 0 ? -22 : 0;
    }

    case SYSCALL_UNIX_ACCEPT:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        sa_un_t *addr = (sa_un_t *)arg2;
        uint32_t *addrlen = (uint32_t *)arg3;
        int flags = (int)arg4;
        int nonblock = !!(flags & UNIX_SOCK_NONBLOCK);
        int cloexec = !!(flags & UNIX_SOCK_CLOEXEC);
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (e->used && e->type == FD_INET_SOCK)
        {
            if (arg4 & ~((uint64_t)UNIX_SOCK_CLOEXEC | UNIX_SOCK_NONBLOCK))
                return -22;
            uint32_t capacity = 0;
            if (addr)
            {
                if (!account_user_buffer(cur, arg3, sizeof(*addrlen), 1))
                    return -14;
                capacity = *addrlen;
                if (capacity > sizeof(zen_sockaddr_in_t))
                    capacity = sizeof(zen_sockaddr_in_t);
                if (capacity && !account_user_buffer(cur, arg2, capacity, 1))
                    return -14;
            }
            if (fd_alloc(cur->fd_table) < 0)
                return -24;
            zsock_t *connection;
            int rc = zsock_accept(e->isock, &connection, nonblock);
            if (rc < 0)
                return rc;
            int newfd = fd_alloc(cur->fd_table);
            if (newfd < 0)
            {
                zsock_release(connection);
                return -24;
            }
            if (addr)
            {
                zen_sockaddr_in_t in = {.sin_family = 2};
                uint16_t port = 0;
                if (zsock_names(connection, 1, in.sin_addr, &port) < 0)
                {
                    zsock_release(connection);
                    return -103;
                }
                in.sin_port = htons(port);
                if (capacity)
                    memcpy(addr, &in, capacity);
                *addrlen = sizeof(in);
            }
            cur->fd_table->entries[newfd] = (fd_entry_t){
                .type = FD_INET_SOCK, .used = 1, .cloexec = cloexec, .isock = connection
            };
            return newfd;
        }
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        unix_sock_t *conn = unix_sock_accept(e->usock);
        if (!conn)
            return -11;
        int newfd = fd_alloc(cur->fd_table);
        if (newfd < 0)
        {
            unix_sock_free(conn);
            return -24;
        }
        fd_entry_t *ne = &cur->fd_table->entries[newfd];
        ne->used = 1;
        ne->type = FD_UNIX_SOCK;
        ne->cloexec = cloexec;
        ne->usock = conn;
        if (nonblock)
            unix_sock_set_nonblock(conn, 1);
        if (addr && addrlen)
        {
            uint32_t max_len = *addrlen;
            if (max_len >= sizeof(sa_un_t))
            {
                addr->family = UNIX_AF_LOCAL;
                unix_sock_getpeername(conn, addr->path, sizeof(addr->path));
            }
            *addrlen = sizeof(sa_un_t);
        }
        return newfd;
    }

    case SYSCALL_UNIX_CONNECT:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        const sa_un_t *addr = (const sa_un_t *)arg2;
        char path[UNIX_PATH_MAX];
        if (!addr)
            return -22;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        int r = unix_sock_copy_user_path(cur, addr, path, sizeof(path));
        if (r < 0)
            return r;
        return unix_sock_connect(e->usock, path) < 0 ? -111 : 0;
    }

    case SYSCALL_UNIX_SEND:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        const void *buf = (const void *)arg2;
        uint32_t len = (uint32_t)arg3;
        const sa_un_t *addr = (const sa_un_t *)arg4;
        char path[UNIX_PATH_MAX];
        const char *path_ptr = NULL;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        if (addr)
        {
            int rr = unix_sock_copy_user_path(cur, addr, path, sizeof(path));
            if (rr < 0)
                return rr;
            path_ptr = path;
        }
        int r = unix_sock_sendto(e->usock, buf, len, path_ptr);
        return r < 0 ? -32 : r;
    }

    case SYSCALL_UNIX_RECV:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        void *buf = (void *)arg2;
        uint32_t len = (uint32_t)arg3;
        sa_un_t *addr = (sa_un_t *)arg4;
        uint32_t *addrlen = (uint32_t *)arg5;
        char path[UNIX_PATH_MAX];
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        int r = unix_sock_recvfrom(e->usock, buf, len, path, sizeof(path));
        if (r >= 0 && addr && addrlen)
        {
            uint32_t max_len = *addrlen;
            if (max_len < sizeof(sa_un_t))
                return -22;
            addr->family = UNIX_AF_LOCAL;
            strncpy(addr->path, path, sizeof(addr->path) - 1);
            addr->path[sizeof(addr->path) - 1] = '\0';
            *addrlen = sizeof(sa_un_t);
        }
        return r < 0 ? -11 : r;
    }

    case SYSCALL_UNIX_SHUTDOWN:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        unix_sock_shutdown(e->usock);
        return 0;
    }

    case SYSCALL_GETSOCKNAME:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        sa_un_t *addr = (sa_un_t *)arg2;
        uint32_t max_len = (uint32_t)arg3;
        uint32_t *actual_len = (uint32_t *)arg4;
        if (!addr)
            return -22;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (e->used && e->type == FD_INET_SOCK)
        {
            zen_sockaddr_in_t *in = (zen_sockaddr_in_t *)arg2;
            uint16_t port = 0;
            if (max_len < sizeof(zen_sockaddr_in_t))
                return -22;
            memset(in, 0, sizeof(*in));
            int r = zsock_names(e->isock, 0, in->sin_addr, &port);
            if (r < 0)
                return (uint64_t)(int64_t)r;
            in->sin_family = 2;
            in->sin_port = htons(port);
            if (actual_len)
                *actual_len = sizeof(zen_sockaddr_in_t);
            return 0;
        }
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        if (max_len < sizeof(sa_un_t))
            return -22;
        addr->family = 1;
        unix_sock_getsockname(e->usock, addr->path, sizeof(addr->path));
        if (actual_len)
            *actual_len = sizeof(sa_un_t);
        return 0;
    }

    case SYSCALL_GETPEERNAME:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int fd = (int)arg1;
        sa_un_t *addr = (sa_un_t *)arg2;
        uint32_t max_len = (uint32_t)arg3;
        uint32_t *actual_len = (uint32_t *)arg4;
        if (!addr)
            return -22;
        if (fd < 0 || fd >= TASK_MAX_FDS)
            return -9;
        fd_entry_t *e = &cur->fd_table->entries[fd];
        if (e->used && e->type == FD_INET_SOCK)
        {
            zen_sockaddr_in_t *in = (zen_sockaddr_in_t *)arg2;
            uint16_t port = 0;
            if (max_len < sizeof(zen_sockaddr_in_t))
                return -22;
            memset(in, 0, sizeof(*in));
            int r = zsock_names(e->isock, 1, in->sin_addr, &port);
            if (r < 0)
                return (uint64_t)(int64_t)r;
            in->sin_family = 2;
            in->sin_port = htons(port);
            if (actual_len)
                *actual_len = sizeof(zen_sockaddr_in_t);
            return 0;
        }
        if (!e->used || e->type != FD_UNIX_SOCK)
            return -88;
        if (max_len < sizeof(sa_un_t))
            return -22;
        addr->family = 1;
        unix_sock_getpeername(e->usock, addr->path, sizeof(addr->path));
        if (actual_len)
            *actual_len = sizeof(sa_un_t);
        return 0;
    }

    case SYSCALL_UNIX_SOCKETPAIR:
    {
        task_t *cur = sched_current_task();
        if (!cur || !cur->fd_table)
            return -1;
        int domain = (int)arg1;
        int type = (int)arg2;
        int *sv = (int *)arg3;
        int base_type = type & 0xF;
        int nonblock = !!(type & UNIX_SOCK_NONBLOCK);
        int cloexec = !!(type & UNIX_SOCK_CLOEXEC);
        if (!sv)
            return -22;
        if (domain != UNIX_AF_LOCAL)
            return -97;
        if (base_type != UNIX_SOCK_STREAM && base_type != UNIX_SOCK_DGRAM)
            return -93;
        int fd0 = fd_alloc(cur->fd_table);
        if (fd0 < 0)
            return -24;
        cur->fd_table->entries[fd0].used = 1;
        int fd1 = fd_alloc(cur->fd_table);
        if (fd1 < 0)
        {
            cur->fd_table->entries[fd0].used = 0;
            return -24;
        }
        cur->fd_table->entries[fd1].used = 1;
        unix_sock_t *a = NULL;
        unix_sock_t *b = NULL;
        if (unix_sock_socketpair(base_type, nonblock, &a, &b) < 0)
        {
            cur->fd_table->entries[fd0].used = 0;
            cur->fd_table->entries[fd1].used = 0;
            return -12;
        }
        fd_entry_t *e0 = &cur->fd_table->entries[fd0];
        fd_entry_t *e1 = &cur->fd_table->entries[fd1];
        memset(e0, 0, sizeof(*e0));
        memset(e1, 0, sizeof(*e1));
        e0->used = 1;
        e0->type = FD_UNIX_SOCK;
        e0->cloexec = cloexec;
        e0->usock = a;
        e1->used = 1;
        e1->type = FD_UNIX_SOCK;
        e1->cloexec = cloexec;
        e1->usock = b;
        sv[0] = fd0;
        sv[1] = fd1;
        return 0;
    }

    default:
        log("Unknown syscall: %lu", 2, 0, num);
        return -1;
    }
}
