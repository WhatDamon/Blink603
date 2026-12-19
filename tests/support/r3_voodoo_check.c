#include <OS.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#define CHECK(expr) do { \
    if (!(expr)) { \
        printf("FAILED line %d: %s\n", __LINE__, #expr); \
        return 1; \
    } \
} while (0)

int main(void)
{
    const char *device = "/dev/3dfx_0";
    uint32 words[35];
    int fd = open(device, O_RDWR);
    int copy;
    area_id area;
    void *page;
    CHECK(fd >= 0);
    /* Closing the original descriptor must leave the duplicate in control. */
    CHECK(open(device, O_RDWR) < 0);
    copy = dup(fd);
    CHECK(copy >= 0);
    CHECK(close(fd) == 0);
    CHECK(open(device, O_RDWR) < 0);
    CHECK(ioctl(copy, 0x64ff, words) == 0);
    CHECK(words[0] == 0x200 && words[4] == 0x1000000);
    CHECK(ioctl(copy, 0x6502, words) < 0);
    CHECK(ioctl(copy, 0x64ff, NULL) < 0);
    CHECK(ioctl(copy, 0x64ff, (char *)words + 1) < 0);
    area = create_area("short request", &page, B_ANY_ADDRESS, 4096, B_NO_LOCK,
                       B_READ_AREA | B_WRITE_AREA);
    CHECK(area >= 0);
    CHECK(ioctl(copy, 0x64ff, (char *)page + 4092) < 0);
    CHECK(set_area_protection(area, B_READ_AREA) == B_OK);
    CHECK(ioctl(copy, 0x64ff, page) < 0);
    CHECK(delete_area(area) == B_OK);
    words[0] = 0;
    words[1] = 2;
    CHECK(ioctl(copy, 0x6500, words) == 0 && words[2] == 0x121a);
    words[0] = 1;
    CHECK(ioctl(copy, 0x6500, words) < 0);
    words[0] = 256;
    CHECK(ioctl(copy, 0x6500, words) < 0);
    words[0] = 0;
    words[1] = 3;
    CHECK(ioctl(copy, 0x6500, words) < 0);
    words[0] = 0x10;
    words[1] = 4;
    CHECK(ioctl(copy, 0x6501, words) < 0);
    words[0] = 4;
    words[1] = 2;
    words[2] = 0;
    CHECK(ioctl(copy, 0x6501, words) < 0);
    CHECK(close(copy) == 0);
    fd = open(device, O_RDWR);
    CHECK(fd >= 0);
    CHECK(close(fd) == 0);
    puts("DRIVER_OK");
    return 0;
}
