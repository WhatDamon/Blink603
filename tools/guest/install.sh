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
    2:bridge:--status|2:bridge:--install|2:bridge:--start|2:bridge:--stop|2:bridge:--remove|\
    2:bridge:--enable-autostart|2:bridge:--disable-autostart|2:bridge:--manual|2:bridge:--autostart)
        component=bridge
        action=${2#--}
        ;;
    1:voodoo:|2:voodoo:--status)
        component=voodoo
        member=bebox-tools/3dfx-beos-ppc-1.0
        if [ "$#" = 2 ]; then action=status; fi
        ;;
    *) echo "Usage: sh INSTALL.SH bbvideo|voodoo|bridge [option]" >&2
       echo "Guest Daemon: --status, --install, --start, --stop, --enable-autostart, --disable-autostart, --remove." >&2
       exit 1 ;;
esac

media=$(cd "$(dirname "$0")/.." && pwd)

find_cd_file()
{
    for path in "$media/$1" "$media/$1;1"; do
        if [ -f "$path" ]; then
            printf '%s\n' "$path"
            return 0
        fi
    done
    return 1
}

archive=
if [ "$component" = voodoo ]; then
    if archive=$(find_cd_file DRIVERS/VOODOO/TOOLS.TGZ); then
        if [ "$action" = status ]; then echo available; exit 0; fi
    else
        if [ "$action" = status ]; then echo unavailable; exit 0; fi
        echo "This Guest Tools CD does not contain the Voodoo tools." >&2
        exit 1
    fi
fi

config=/boot/home/config
root=$config/blink603-tools
target=$config/add-ons/app_server/bbvideo

bridge_target=$root/Bridge
bridge_startup=$config/boot/UserBootscript
bridge_finish=$config/boot/UserShutdownFinishScript
bridge_finish_begin='# BEGIN Blink603 Guest Daemon shutdown'
bridge_finish_end='# END Blink603 Guest Daemon shutdown'
bridge_begin='# BEGIN Blink603 Clipboard Service'
bridge_end='# END Blink603 Clipboard Service'

if [ "$component" = bridge ] && [ "$action" = status ]; then
    if ! find_cd_file SERVICES/BRIDGE >/dev/null; then echo unavailable
    elif [ ! -f "$bridge_target" ]; then echo missing
    elif [ -f "$bridge_startup" ] &&
         awk -v marker="$bridge_begin" '$0 == marker { found=1 } END { exit !found }' "$bridge_startup"; then
        echo autostart
    else echo installed
    fi
    exit 0
fi

check_regular()
{
    if [ -L "$1" ] || { [ -e "$1" ] && [ ! -f "$1" ]; }; then
        echo "An existing file blocks the operation: $1" >&2
        exit 1
    fi
}

copy_preserving_metadata()
{
    cp -p "$1" "$2" || return 1
    if command -v copyattr >/dev/null 2>&1; then
        copyattr "$1" "$2" || return 1
    fi
}

stage_boot_script()
{
    # $5 is an optional command. Place the finish hook before existing commands.
    if [ ! -f "$1" ] && [ -z "$5" ]; then return; fi
    input=$1
    if [ ! -f "$input" ]; then input=/dev/null; fi
    if ! awk -v begin="$3" -v end="$4" -v command="$5" -v prepend="$6" '
        function emit() { if (command != "") { print begin; print command; print end } }
        NR == 1 && prepend && substr($0, 1, 2) == "#!" { print; emit(); next }
        NR == 1 && prepend { emit() }
        $0 == begin { if (in_block) bad=1; in_block=1; next }
        $0 == end { if (!in_block) bad=1; in_block=0; next }
        !in_block { print }
        END { if (in_block || bad) exit 1; if (!prepend || !NR) emit() }
    ' "$input" > "$lock/script"; then
        echo "Could not update the managed block in $1." >&2
        exit 1
    fi
    if [ -f "$1" ]; then
        if cmp -s "$1" "$lock/script"; then return; fi
        copy_preserving_metadata "$1" "$lock/staged/$2"
        if [ ! -w "$lock/staged/$2" ]; then
            chmod u+w "$lock/staged/$2"
            cat "$lock/script" > "$lock/staged/$2"
            chmod u-w "$lock/staged/$2"
        else
            cat "$lock/script" > "$lock/staged/$2"
        fi
    else
        mv "$lock/script" "$lock/staged/$2"
    fi
}

bridge_path()
{
    case "$1" in
        Bridge) printf '%s\n' "$bridge_target" ;;
        UserBootscript) printf '%s\n' "$bridge_startup" ;;
        UserShutdownFinishScript) printf '%s\n' "$bridge_finish" ;;
    esac
}

apply_bridge_file()
{
    destination=$(bridge_path "$1")
    if [ -f "$destination" ]; then
        copy_preserving_metadata "$destination" "$lock/previous/$1"
    fi
    changed="$1 $changed"
    if [ -f "$lock/staged/$1" ]; then
        mv -f "$lock/staged/$1" "$destination"
    else
        rm -f "$destination"
    fi
}

start_bridge()
{
    if ! "$bridge_target" --running; then
        "$bridge_target" </dev/null >"$root/Bridge.log" 2>&1 &
        daemon_pid=$!
        for attempt in 1 2 3 4 5; do
            if "$bridge_target" --ready; then break; fi
            if ! kill -0 "$daemon_pid" 2>/dev/null; then break; fi
            sleep 1
        done
    fi
    if ! "$bridge_target" --ready; then
        if "$bridge_target" --running; then
            echo "A Guest Daemon is running without a status response. Stop it and start again, or restart BeOS." >&2
        else
            echo "The Guest Daemon did not start. Check serial port 2 and $root/Bridge.log." >&2
        fi
        return 1
    fi
    "$bridge_target" --connection
}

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
changed=
succeeded=no
cleanup()
{
    if [ "$succeeded" = no ]; then
        for name in $changed; do
            restore=$(bridge_path "$name")
            if [ -f "$lock/previous/$name" ]; then
                mv -f "$lock/previous/$name" "$restore" || return 1
            else
                rm -f "$restore" || return 1
            fi
        done
        for path in $installed; do rm -f "$path"; done
    fi
    rm -rf "$lock"
}
trap cleanup 0
trap 'exit 1' HUP INT TERM

if [ "$component" = bridge ]; then
    for path in "$bridge_target" "$bridge_startup" "$bridge_finish"; do
        check_regular "$path"
    done
    case "$action" in
        start|stop|enable-autostart|disable-autostart|remove)
            if [ ! -f "$bridge_target" ]; then
                echo "Install Guest Daemon first." >&2
                exit 1
            fi ;;
    esac
    case "$action" in
        start) start_bridge; succeeded=yes; exit 0 ;;
    esac

    mkdir "$lock/staged" "$lock/previous"
    # This path also migrates the managed hook on instances with the original daemon.
    case "$action" in
        install|manual|autostart)
            if ! binary=$(find_cd_file SERVICES/BRIDGE); then
                echo "This Guest Tools CD does not contain the guest daemon." >&2
                exit 1
            fi
            if [ ! -f "$bridge_target" ] || ! cmp -s "$binary" "$bridge_target"; then
                cp "$binary" "$lock/staged/Bridge"
                chmod 755 "$lock/staged/Bridge"
                if command -v addattr >/dev/null 2>&1; then
                    addattr -t int BEOS:APP_FLAGS 4 "$lock/staged/Bridge"
                fi
            fi
            stage_boot_script "$bridge_finish" UserShutdownFinishScript "$bridge_finish_begin" "$bridge_finish_end" \
                '"/boot/home/config/blink603-tools/Bridge" --shutdown-finish >/dev/null 2>&1 || :' 1
            ;;
        remove)
            stage_boot_script "$bridge_finish" UserShutdownFinishScript "$bridge_finish_begin" "$bridge_finish_end" "" 1
            ;;
    esac
    case "$action" in
        autostart|enable-autostart)
            stage_boot_script "$bridge_startup" UserBootscript "$bridge_begin" "$bridge_end" \
                '"/boot/home/config/blink603-tools/Bridge" </dev/null >/dev/null 2>&1 &' 0
            ;;
        disable-autostart|remove)
            stage_boot_script "$bridge_startup" UserBootscript "$bridge_begin" "$bridge_end" "" 0
            ;;
    esac
    mkdir -p "$config/boot"
    if [ "$action" = stop ] || [ "$action" = remove ]; then
        # Use the disc's controls even when the installed binary predates them.
        binary=$(find_cd_file SERVICES/BRIDGE)
        cp "$binary" "$lock/controller"
        chmod 755 "$lock/controller"
        "$lock/controller" --stop
    fi
    for name in Bridge UserShutdownFinishScript UserBootscript; do
        if [ -f "$lock/staged/$name" ] || { [ "$name" = Bridge ] && [ "$action" = remove ]; }; then
            apply_bridge_file "$name"
        fi
    done
    succeeded=yes
    case "$action" in
        install)
            echo "Guest Daemon files installed."
            if "$bridge_target" --running; then
                echo "To load the installed version, stop Guest Daemon and start it again, or restart BeOS."
            fi ;;
        manual|autostart) echo "Guest Daemon files installed."; start_bridge ;;
        enable-autostart) echo "Guest Daemon will start with BeOS." ;;
        disable-autostart) echo "Guest Daemon will no longer start with BeOS." ;;
        stop) echo "Guest Daemon stopped." ;;
        remove) echo "Guest Daemon removed." ;;
    esac
    exit 0
fi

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
    # BeOS tar needs parent directories when extracting individual members.
    mkdir -p "$driver/driver" "$driver/lib/voodoo1" "$driver/opengl/lib" "$driver/tests/voodoo1"
    (cd "$lock" && gunzip -c "$archive" | tar xf - \
        "$member/LICENSE-3DFX.txt" "$member/opengl/COPYRIGHT-Mesa.txt" \
        "$member/driver/thdfx" "$member/lib/voodoo1/lib3DfxGlide2X.so" \
        "$member/opengl/lib/libMesaGL.so" "$member/opengl/lib/libMesaGLU.so" \
        "$member/opengl/lib/libGL.so" "$member/tests/voodoo1/glidereset" \
        "$member/opengl/voodoo") || exit 1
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
    chmod "$3" "$1"
    mv "$1" "$2"
}

copy_cd_source()
{
    if source=$(find_cd_file "$1"); then
        cp "$source" "$2"
        return $?
    fi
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
        if binary=$(find_cd_file DRIVERS/BBVIDEO/BBVIDEO.BIN); then
            cp "$binary" "$driver/bbvideo"
            binary=$driver/bbvideo
        elif [ -f /boot/develop/etc/makefile-engine ] && command -v make >/dev/null 2>&1; then
            copy_cd_source SOURCE/BBVIDEO/BBVIDEO.C "$driver/bbvideo.c" || exit 1
            copy_cd_source SOURCE/BBVIDEO/BBVIDEO.MAK "$driver/Makefile" || exit 1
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
