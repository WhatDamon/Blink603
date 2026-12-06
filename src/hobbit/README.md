# Blink603 Hobbit backend

`blink603_hobbit` is a C++17 static library with a [C API](hobbit.h). It
requires zlib for compressed QCOW2 blocks.

- Create the machine with `blink_hobbit_create`, then boot or restart with
  `blink_hobbit_boot`. A failed restart preserves the previous machine
  and mounted disks. Use `blink_hobbit_save` before destroying a machine
  to persist pending RTC and NVRAM changes.
- An explicit kernel overrides media discovery. Otherwise the backend
  searches for `/system/kernel` on the floppy, then on SCSI disks in ID
  order.
- Floppy and SCSI media accept raw or QCOW2 images. QCOW2 writers hold
  exclusive advisory locks and readers hold shared locks. A backing
  chain can contain at most 32 images, including its top image and base.

Run the standalone synthetic suites with CMake.

```sh
cmake -S src/hobbit -B .local/hobbit-build -DBLINK603_HOBBIT_TESTS=ON
cmake --build .local/hobbit-build
ctest --test-dir .local/hobbit-build --output-on-failure
```

## Upstream snapshot

`vendor/` preserves upstream paths and the MIT license for the sources
from `johnrash/bebox` at commit `938296be74b5a356fdf2277c17ea0d943cad14dd`.
[Upstream source](https://github.com/johnrash/bebox) · [License](vendor/LICENSE)

When updating the snapshot, save the diff against the pinned upstream
commit. Import the required files and license, adjust the CMake source
list and update the pin. Reapply the local differences that still apply,
then run the standalone suites. Commit the upstream import and local
adaptations separately.
