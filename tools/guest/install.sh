#!/bin/sh
# Install one component inside BeOS PowerPC.
set -e

upgrade=no
case "$#:${1:-}:${2:-}" in
    1:bbvideo:|2:bbvideo:--upgrade)
        component=bbvideo
        member=bebox-tools/bbvideo
        if [ "${2:-}" = --upgrade ]; then upgrade=yes; fi
        ;;
    1:voodoo:) component=voodoo; member=bebox-tools/3dfx-beos-ppc-1.0 ;;
    *) echo "Usage: sh INSTALL.SH bbvideo [--upgrade] | voodoo" >&2; exit 1 ;;
esac

media=$(cd "$(dirname "$0")" && pwd)
archive=
for name in TOOLS.TGZ "TOOLS.TGZ;1" tools.tgz "tools.tgz;1"; do
    if [ -f "$media/$name" ]; then archive=$media/$name; break; fi
done
if [ "$component" = voodoo ] && [ -z "$archive" ]; then
    echo "This Guest Tools CD does not contain the Voodoo tools." >&2
    exit 1
fi

config=/boot/home/config
root=$config/blink603-tools
mkdir -p "$root"
lock=$root/.install
if ! mkdir "$lock"; then
    echo "Could not acquire the guest tools installation lock." >&2
    exit 1
fi
installed=
succeeded=no
cleanup()
{
    if [ "$succeeded" = no ]; then
        for path in $installed; do rm -f "$path"; done
    fi
    rm -rf "$lock"
}
trap cleanup 0
trap 'exit 1' HUP INT TERM

if [ "$upgrade" = no ] && { [ -e "$root/$component" ] || [ -L "$root/$component" ]; }; then
    echo "$component is already installed in $root." >&2
    exit 1
fi
driver=$lock/$member
if [ "$component" = voodoo ]; then
    gunzip -t "$archive"
    (cd "$lock" && gunzip -c "$archive" | tar xf - "$member")
else
    mkdir -p "$driver"
fi

check_destination()
{
    if [ -e "$1" ] || [ -L "$1" ]; then
        echo "An existing file blocks installation: $1" >&2
        exit 1
    fi
}

install_file()
{
    mkdir -p "$(dirname "$2")"
    check_destination "$2"
    installed="$installed $2"
    cp "$1" "$2"
    chmod "$3" "$2"
}

copy_cd_source()
{
    for name in "$1" "$1;1"; do
        if [ -f "$media/$name" ]; then
            cp "$media/$name" "$2"
            return $?
        fi
    done
    echo "$1 is missing from the guest tools CD." >&2
    return 1
}

case "$component" in
    bbvideo)
        target=$config/add-ons/app_server/bbvideo
        if [ "$upgrade" = yes ]; then
            if [ ! -f "$target" ] || [ -L "$target" ]; then
                echo "No existing bbvideo add-on to upgrade." >&2
                exit 1
            fi
        else
            check_destination "$target"
        fi
        binary=$driver/obj.ppc/bbvideo
        if [ -f /boot/develop/etc/makefile-engine ] && command -v make >/dev/null 2>&1; then
            copy_cd_source BBVIDEO.C "$driver/bbvideo.c" || exit 1
            copy_cd_source BBVIDEO.MAK "$driver/Makefile" || exit 1
            if ! (cd "$driver" && make) || [ ! -f "$binary" ]; then
                echo "Could not build bbvideo with the BeOS PowerPC development tools." >&2
                exit 1
            fi
        else
            binary=
            for name in BBVIDEO.BIN "BBVIDEO.BIN;1" bbvideo.bin "bbvideo.bin;1"; do
                if [ -f "$media/$name" ]; then binary=$media/$name; break; fi
            done
            if [ -z "$binary" ]; then
                echo "Install the BeOS PowerPC development tools or use a CD with BBVIDEO.BIN." >&2
                exit 1
            fi
            cp "$binary" "$driver/bbvideo" || exit 1
            binary=$driver/bbvideo
        fi
        if [ "$upgrade" = yes ]; then
            backup=$root/bbvideo.previous-$$
            check_destination "$backup"
            cp "$binary" "$lock/bbvideo.new" && chmod 755 "$lock/bbvideo.new" || exit 1
            cp -p "$target" "$lock/bbvideo.old" && mv "$lock/bbvideo.old" "$backup" || exit 1
            mv -f "$lock/bbvideo.new" "$target" || exit 1
            succeeded=yes
            echo "bbvideo upgraded. Restart BeOS. The previous add-on is in $backup."
            exit 0
        fi
        install_file "$binary" "$target" 755
        ;;
    voodoo)
        drivers=$config/add-ons/kernel/drivers
        lib=$config/lib
        bin=$config/bin
        for path in "$drivers/bin/thdfx" "$drivers/dev/thdfx" "$lib/lib3DfxGlide2X.so" \
                    "$lib/libMesaGL.so" "$lib/libMesaGLU.so" "$lib/voodoo/libGL.so" \
                    "$bin/glidereset" "$bin/voodoo"; do
            check_destination "$path"
        done
        install_file "$driver/driver/thdfx" "$drivers/bin/thdfx" 755
        install_file "$driver/lib/voodoo1/lib3DfxGlide2X.so" "$lib/lib3DfxGlide2X.so" 755
        install_file "$driver/opengl/lib/libMesaGL.so" "$lib/libMesaGL.so" 755
        install_file "$driver/opengl/lib/libMesaGLU.so" "$lib/libMesaGLU.so" 755
        install_file "$driver/opengl/lib/libGL.so" "$lib/voodoo/libGL.so" 755
        install_file "$driver/tests/voodoo1/glidereset" "$bin/glidereset" 755
        install_file "$driver/opengl/voodoo" "$bin/voodoo" 755
        mkdir -p "$drivers/dev"
        ln -s ../bin/thdfx "$drivers/dev/thdfx"
        installed="$installed $drivers/dev/thdfx"
        ;;
esac

mv "$driver" "$root/$component"
succeeded=yes
echo "$component installed. Restart the guest with the matching device enabled."
