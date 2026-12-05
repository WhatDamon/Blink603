#ifndef BLINK603_HOBBIT_RUN_H
#define BLINK603_HOBBIT_RUN_H

typedef struct {
    unsigned ram_mb;
    const char *scsi[7], *floppy, *kernel;
    const char *serial, *serial_port[2], *shot;
    const char *config;
    int try_pending;
    double seconds;
    int headless, noui, fast;
    int (*interrupted)(void);
    void (*report_startup)(const char *error);
} hobbit_run_options;

int hobbit_run(const hobbit_run_options *opt);

#endif
