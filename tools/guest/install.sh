#!/bin/sh
# Install one component inside BeOS PowerPC.
set -e

action=install
case "$#:${1:-}:${2:-}" in
    1:bbvideo:|2:bbvideo:--upgrade|2:bbvideo:--rollback|2:bbvideo:--status)
        component=bbvideo
        member=bebox-tools/bbvideo
        if [ "$#" = 2 ]; then action=${2#--}; fi
        ;;
    1:voodoo:) component=voodoo; member=bebox-tools/3dfx-beos-ppc-1.0 ;;
    *) echo "Usage: sh INSTALL.SH bbvideo [--upgrade | --rollback | --status] | voodoo" >&2; exit 1 ;;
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
target=$config/add-ons/app_server/bbvideo

previous_bbvideo()
{
    previous=$root/bbvideo.previous
    if [ -f "$previous" ] && [ ! -L "$previous" ]; then return; fi
    previous=
    for path in "$root"/bbvideo.previous-*; do
        if [ -f "$path" ] && [ ! -L "$path" ] &&
           { [ -z "$previous" ] || [ "$path" -nt "$previous" ]; }; then
            previous=$path
        fi
    done
}

if [ "$action" = status ]; then
    if [ -L "$target" ] || { [ -e "$target" ] && [ ! -f "$target" ]; }; then
        echo blocked
    elif [ ! -f "$target" ]; then
        echo missing
    else
        previous_bbvideo
        if [ -n "$previous" ]; then echo rollback; else echo installed; fi
    fi
    exit 0
fi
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

if [ "$action" = rollback ]; then
    previous_bbvideo
    if [ ! -f "$target" ] || [ -L "$target" ] || [ -z "$previous" ]; then
        echo "No previous bbvideo add-on is available to restore." >&2
        exit 1
    fi
    cp -p "$previous" "$lock/bbvideo.restore"
    mv -f "$lock/bbvideo.restore" "$target"
    succeeded=yes
    if ! rm "$previous"; then
        echo "The driver was restored, but its backup could not be removed." >&2
        exit 1
    fi
    echo "bbvideo restored. Restart BeOS to load the previous driver."
    exit 0
fi

if [ "$action" = install ] && [ "$component" = voodoo ] &&
   { [ -e "$root/$component" ] || [ -L "$root/$component" ]; }; then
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
        if [ "$action" = upgrade ]; then
            if [ ! -f "$target" ] || [ -L "$target" ]; then
                echo "No existing bbvideo add-on to upgrade." >&2
                exit 1
            fi
        else
            check_destination "$target"
        fi
        binary=
        for name in BBVIDEO.BIN "BBVIDEO.BIN;1" bbvideo.bin "bbvideo.bin;1"; do
            if [ -f "$media/$name" ]; then binary=$media/$name; break; fi
        done
        if [ -n "$binary" ]; then
            cp "$binary" "$driver/bbvideo"
            binary=$driver/bbvideo
        elif [ -f /boot/develop/etc/makefile-engine ] && command -v make >/dev/null 2>&1; then
            copy_cd_source BBVIDEO.C "$driver/bbvideo.c" || exit 1
            copy_cd_source BBVIDEO.MAK "$driver/Makefile" || exit 1
            binary=$driver/obj.ppc/bbvideo
            if ! (cd "$driver" && make) || [ ! -f "$binary" ]; then
                echo "Could not build bbvideo with the BeOS PowerPC development tools." >&2
                exit 1
            fi
        else
            echo "Install the BeOS PowerPC development tools or use a CD with BBVIDEO.BIN." >&2
            exit 1
        fi
        if [ "$action" = upgrade ]; then
            backup=$root/bbvideo.previous
            if [ -L "$backup" ] || { [ -e "$backup" ] && [ ! -f "$backup" ]; }; then
                echo "An existing file blocks the bbvideo backup: $backup" >&2
                exit 1
            fi
            cp "$binary" "$lock/bbvideo.new" && chmod 755 "$lock/bbvideo.new" || exit 1
            if ! cmp -s "$binary" "$target"; then
                cp -p "$target" "$lock/bbvideo.old"
                mv -f "$lock/bbvideo.old" "$backup"
            else
                succeeded=yes
                echo "This bbvideo driver is already installed."
                exit 0
            fi
            mv -f "$lock/bbvideo.new" "$target" || exit 1
            succeeded=yes
            echo "bbvideo upgraded. Restart BeOS. The previous add-on is in $backup."
            exit 0
        fi
        mkdir -p "$(dirname "$target")"
        chmod 755 "$binary"
        mv "$binary" "$target"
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

if [ "$component" = voodoo ]; then mv "$driver" "$root/$component"; fi
succeeded=yes
echo "$component installed. Restart the guest with the matching device enabled."
