#include "plat.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdatomic.h>
#include <unistd.h>

static const int fault_signals[] = {SIGSEGV, SIGBUS, SIGFPE, SIGILL};
static _Alignas(max_align_t) unsigned char main_stack[64 * 1024];
static _Atomic uintptr_t main_stack_base, main_stack_size;
static _Atomic int record_fd = -1;

#if defined(__clang__) || defined(__GNUC__)
/* The record's address must be on the signal stack, including in ASan builds. */
__attribute__((no_sanitize_address))
#endif
static void record_host_fault(int signo, siginfo_t *info, void *context)
{
    (void)context;
    unsigned char record[24] = {'B', 'B', 'O', 'X', 'F', 'L', 'T', '1'};
    const uintptr_t current = (uintptr_t)record;
    const uintptr_t base = atomic_load_explicit(&main_stack_base, memory_order_relaxed);
    const uintptr_t size = atomic_load_explicit(&main_stack_size, memory_order_relaxed);
    const int code = info ? info->si_code : 0;
    uint64_t address = 0;
    if (info &&
        ((signo == SIGSEGV && (code == SEGV_MAPERR || code == SEGV_ACCERR)) ||
         (signo == SIGBUS && (code == BUS_ADRALN || code == BUS_ADRERR || code == BUS_OBJERR))))
        address = (uintptr_t)info->si_addr;

    record[8] = (unsigned char)signo;
    record[9] = current - base < size ? 'M' : 'W';
    for (unsigned i = 0; i < 4; i++) record[12 + i] = (unsigned char)((uint32_t)code >> (8 * i));
    for (unsigned i = 0; i < 8; i++) record[16 + i] = (unsigned char)(address >> (8 * i));
    const int fd = atomic_exchange_explicit(&record_fd, -1, memory_order_relaxed);
    if (fd >= 0) (void)write(fd, record, sizeof record);

    /* Darwin can keep a SA_SIGINFO handler installed for a worker thread. */
    struct sigaction disposition = {.sa_handler = SIG_DFL};
    sigemptyset(&disposition.sa_mask);
    if (sigaction(signo, &disposition, NULL) != 0 || raise(signo) != 0)
        _exit(128 + signo);
}

int plat_install_host_fault_log(const char *path)
{
    stack_t previous_stack;
    struct sigaction previous_actions[sizeof fault_signals / sizeof fault_signals[0]];
    const unsigned count = sizeof fault_signals / sizeof fault_signals[0];
    unsigned installed = 0;

    if (!atomic_is_lock_free(&record_fd) || !atomic_is_lock_free(&main_stack_base) ||
        !atomic_is_lock_free(&main_stack_size)) {
        errno = ENOTSUP;
        return -1;
    }
    if (sigaltstack(NULL, &previous_stack) != 0) return -1;
    const int new_stack = (previous_stack.ss_flags & SS_DISABLE) != 0;
    if (new_stack) {
        const stack_t stack = {.ss_sp = main_stack, .ss_size = sizeof main_stack};
        if (sigaltstack(&stack, NULL) != 0) return -1;
    }
    atomic_store_explicit(&main_stack_base,
                          (uintptr_t)(new_stack ? main_stack : previous_stack.ss_sp),
                          memory_order_relaxed);
    atomic_store_explicit(&main_stack_size,
                          new_stack ? sizeof main_stack : previous_stack.ss_size,
                          memory_order_relaxed);

    struct sigaction action = {.sa_sigaction = record_host_fault,
                               .sa_flags = SA_SIGINFO | SA_ONSTACK};
    sigemptyset(&action.sa_mask);
    for (unsigned i = 0; i < count; i++) sigaddset(&action.sa_mask, fault_signals[i]);
    for (; installed < count; installed++) {
        if (sigaction(fault_signals[installed], &action, &previous_actions[installed]) != 0)
            goto restore;
    }

    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0 && fd <= STDERR_FILENO) {
        /* Keep the record separate from application streams even when redirected or closed. */
        const int private_fd = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        const int error = errno;
        (void)close(fd);
        fd = private_fd;
        if (fd < 0) errno = error;
    }
    if (fd >= 0) {
        atomic_store_explicit(&record_fd, fd, memory_order_relaxed);
        return 0;
    }

restore:;
    const int error = errno;
    while (installed) {
        --installed;
        (void)sigaction(fault_signals[installed], &previous_actions[installed], NULL);
    }
    if (new_stack) (void)sigaltstack(&previous_stack, NULL);
    errno = error;
    return -1;
}
