#include "platform/plat.h"

#include <pthread.h>
#include <signal.h>
#include <string.h>
#include <sys/mman.h>

static void *fault_worker(void *unused)
{
    (void)unused;
    raise(SIGILL);
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc != 3 || plat_install_host_fault_log(argv[1]) != 0) return 2;
    if (strcmp(argv[2], "worker") == 0) {
        pthread_t worker;
        if (pthread_create(&worker, NULL, fault_worker, NULL) != 0) return 3;
        return pthread_join(worker, NULL) != 0 ? 4 : 5;
    }
    if (strcmp(argv[2], "main") != 0) return 2;
    void *page = mmap(NULL, 4096, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) return 3;
    *(volatile unsigned char *)page = 1;
    return 4;
}
