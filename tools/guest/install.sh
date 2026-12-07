#!/bin/sh
# Install one component inside BeOS PowerPC.
set -e

action=install
case "$#:${1:-}:${2:-}" in
    1:bbvideo:|2:bbvideo:--upgrade|2:bbvideo:--rollback|2:bbvideo:--remove|2:bbvideo:--status)
        component=bbvideo
        member=bebox-tools/bbvideo
        if [ "$#" = 2 ]; then action=${2#--}; fi
        ;;
    2:bridge:--status|2:bridge:--install|2:bridge:--start|2:bridge:--stop|2:bridge:--remove|\
    2:bridge:--enable-autostart|2:bridge:--disable-autostart|2:bridge:--manual|2:bridge:--autostart)
        component=bridge
        action=${2#--}
        ;;
    1:voodoo:|2:voodoo:--remove|2:voodoo:--status)
        component=voodoo
        member=bebox-tools/3dfx-beos-ppc-1.0
        if [ "$#" = 2 ]; then action=${2#--}; fi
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

config=/boot/home/config
root=$config/blink603-tools
archive=
if [ "$component" = voodoo ]; then
    if [ "$action" = status ]; then
        if [ -d "$root/voodoo" ] && [ ! -L "$root/voodoo" ]; then echo installed
        elif find_cd_file DRIVERS/VOODOO/TOOLS.TGZ >/dev/null; then echo available
        else echo unavailable; fi
        exit 0
    fi
    if [ "$action" = install ] && ! archive=$(find_cd_file DRIVERS/VOODOO/TOOLS.TGZ); then
        echo "This Guest Tools CD does not contain the Voodoo tools." >&2
        exit 1
    fi
fi

target=$config/add-ons/app_server/bbvideo
bbvideo_record=$root/bbvideo.installed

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
removed=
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
        for path in $removed; do
            mv -f "$lock/removed/$path" "$config/$path" || return 1
        done
        for path in $installed; do rm -f "$config/$path"; done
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

remove_installed_file()
{
    mkdir -p "$lock/removed/$(dirname "$1")"
    mv "$config/$1" "$lock/removed/$1"
    removed="$1 $removed"
}

if [ "$component" = bbvideo ] && [ "$action" = remove ]; then
    check_regular "$target"
    previous_bbvideo
    if [ -n "$previous" ]; then
        echo "Restore the previous bbvideo add-on first." >&2
        exit 1
    fi
    if ! cmp -s "$target" "$bbvideo_record"; then
        if ! binary=$(find_cd_file DRIVERS/BBVIDEO/BBVIDEO.BIN) || ! cmp -s "$target" "$binary"; then
            echo "Could not verify that this bbvideo add-on belongs to Blink603 Guest Tools." >&2
            exit 1
        fi
    fi
    remove_installed_file add-ons/app_server/bbvideo
    if [ -f "$bbvideo_record" ]; then remove_installed_file blink603-tools/bbvideo.installed; fi
    succeeded=yes
    echo "bbvideo removed. Shut down BeOS and select a working display adapter before booting again."
    exit 0
fi

if [ "$action" = rollback ]; then
    previous_bbvideo
    if [ ! -f "$target" ] || [ -L "$target" ] || [ -z "$previous" ]; then
        echo "No previous bbvideo add-on is available to restore." >&2
        exit 1
    fi
    copy_preserving_metadata "$previous" "$lock/bbvideo.restore"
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
    if [ "$action" = remove ] && { [ ! -d "$root/voodoo" ] || [ -L "$root/voodoo" ]; }; then
        echo "No managed Voodoo installation was found." >&2
        exit 1
    fi
    if [ "$action" = remove ] && [ -f "$root/voodoo/driver/thdfx" ]; then
        driver=$root/voodoo
    else
        if [ "$action" = remove ] && ! archive=$(find_cd_file DRIVERS/VOODOO/TOOLS.TGZ); then
            echo "Insert a Guest Tools CD with the Voodoo archive to verify this installation." >&2
            exit 1
        fi
        gunzip -t "$archive"
        # BeOS tar needs parent directories when extracting individual members.
        mkdir -p "$driver/driver" "$driver/lib/voodoo1" "$driver/opengl/lib" "$driver/tests/voodoo1"
        (cd "$lock" && gunzip -c "$archive" | tar xf - \
            "$member/LICENSE-3DFX.txt" "$member/opengl/COPYRIGHT-Mesa.txt" \
            "$member/driver/thdfx" "$member/lib/voodoo1/lib3DfxGlide2X.so" \
            "$member/opengl/lib/libMesaGL.so" "$member/opengl/lib/libMesaGLU.so" \
            "$member/opengl/lib/libGL.so" "$member/tests/voodoo1/glidereset" \
            "$member/opengl/voodoo") || exit 1
    fi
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
    installed="${2#"$config"/} $installed"
    chmod "$3" "$1"
    copy_preserving_metadata "$1" "$2"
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

voodoo_files()
{
    if [ "$action" = remove ]; then
        link=$config/add-ons/kernel/drivers/dev/thdfx
        if [ -e "$link" ] || [ -L "$link" ]; then
            if [ ! -L "$link" ] || ! cmp -s "$link" "$driver/driver/thdfx"; then
                echo "The Voodoo device link has changed: $link" >&2
                exit 1
            fi
        fi
    fi
    while read -r source_path destination_path; do
        destination=$config/$destination_path
        if [ "$action" = remove ]; then
            if [ ! -e "$destination" ] && [ ! -L "$destination" ]; then continue; fi
            if [ -L "$destination" ] || ! cmp -s "$driver/$source_path" "$destination"; then
                echo "An installed Voodoo file has changed: $destination" >&2
                exit 1
            fi
        else
            check_destination "$destination"
        fi
    done < "$lock/voodoo-files"
    if [ "$action" = remove ] && [ -L "$link" ]; then
        remove_installed_file add-ons/kernel/drivers/dev/thdfx
    fi
    while read -r source_path destination_path; do
        if [ "$action" = remove ]; then
            if [ -f "$config/$destination_path" ]; then remove_installed_file "$destination_path"; fi
        else
            install_file "$driver/$source_path" "$config/$destination_path" 755
        fi
    done < "$lock/voodoo-files"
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
                copy_preserving_metadata "$target" "$lock/bbvideo.old"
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
        check_regular "$bbvideo_record"
        cp "$binary" "$lock/bbvideo.record"
        mv "$binary" "$target"
        installed="add-ons/app_server/bbvideo $installed"
        mv -f "$lock/bbvideo.record" "$bbvideo_record"
        ;;
    voodoo)
        cat > "$lock/voodoo-files" <<'EOF'
driver/thdfx add-ons/kernel/drivers/bin/thdfx
lib/voodoo1/lib3DfxGlide2X.so lib/lib3DfxGlide2X.so
opengl/lib/libMesaGL.so lib/libMesaGL.so
opengl/lib/libMesaGLU.so lib/libMesaGLU.so
opengl/lib/libGL.so lib/voodoo/libGL.so
tests/voodoo1/glidereset bin/glidereset
opengl/voodoo bin/voodoo
EOF
        link=$config/add-ons/kernel/drivers/dev/thdfx
        if [ "$action" = install ]; then check_destination "$link"; fi
        voodoo_files
        if [ "$action" = remove ]; then
            remove_installed_file blink603-tools/voodoo
            succeeded=yes
            echo "Voodoo removed. Shut down BeOS and disable the Voodoo accelerator."
            exit 0
        fi
        mkdir -p "$(dirname "$link")"
        ln -s ../bin/thdfx "$link"
        installed="add-ons/kernel/drivers/dev/thdfx $installed"
        ;;
esac

if [ "$component" = voodoo ]; then mv "$driver" "$root/$component"; fi
succeeded=yes
echo "$component installed. Restart the guest with the matching device enabled."
