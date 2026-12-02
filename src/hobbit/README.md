# Blink603 Hobbit backend

`blink603_hobbit` is a C++17 static library with the C interface in
`hobbit.h`. Building requires CMake, a C++17 toolchain, and system zlib
(for compressed QCOW2 blocks). All emulator sources are vendored.

Call `blink_hobbit_create` to copy the configuration and `blink_hobbit_boot`
to open media and start execution. For a restart, call `blink_hobbit_boot`
again. It saves dirty NVRAM, rereads boot media, and installs a fresh machine
only if the boot succeeds. A failed restart leaves the previous machine
running. Call `blink_hobbit_save` before destroying a machine whose NVRAM
changes should persist.

The kernel override takes precedence over boot media. With no override, boot
looks for `/system/kernel` on the floppy and then on SCSI disks in ID order.
SCSI and floppy paths refer to raw or QCOW2 disk images. Floppy insertion or
ejection takes effect on drive 1 and is reflected in the next boot. No guest
ROMs, kernels, or disk images are bundled.

Build and run the synthetic suites independently of the host app:

```sh
cmake -S src/hobbit -B .local/hobbit-build -DBLINK603_HOBBIT_TESTS=ON
cmake --build .local/hobbit-build
ctest --test-dir .local/hobbit-build --output-on-failure
```

## Vendored source

`vendor/` contains the Hobbit machine and its dependency closure from
[johnrash/bebox](https://github.com/johnrash/bebox) at commit
`938296be74b5a356fdf2277c17ea0d943cad14dd`. Its directory layout matches upstream.
The full MIT license is in `vendor/LICENSE`. The synthetic CPU, disassembler and volume tests are in `tests/core.cpp`.

The Blink603 changes to vendored files are limited to the KBC (Blink scan-code
stream decoding and input acceptance reporting) and the floppy controller
(image geometry validation and cancellation of in-flight commands at media
change).
