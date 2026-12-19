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
    1:voodoo:|2:voodoo:--remove|2:voodoo:--status|2:voodoo:--upgrade|2:voodoo:--rollback)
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
r3_target=/boot/beos/system/add-ons/kernel/drivers/thdfx
managed_path()
{
    case "$1" in
        r3-thdfx) printf '%s\n' "$r3_target" ;;
        *) printf '%s\n' "$config/$1" ;;
    esac
}

if [ "$component" = voodoo ]; then
    # R3's uname reports release 1, also used by earlier BeOS discs.
    layout=unsupported
    case "$(uname -srm)" in
        "BeOS 1 BeBox")
            if LC_ALL=C grep -q 'R3..1991-1998 Be Incorporated' /boot/beos/system/kernel_joe; then
                layout=r3
            fi ;;
        "BeOS 4.0 BeBox"|"BeOS 4.5 BeBox"|"BeOS 5.0 BeBox") layout=standard ;;
    esac
    current=$root/voodoo
    backup=$root/voodoo.previous
    available=unavailable
    if archive=$(find_cd_file DRIVERS/VOODOO/TOOLS.TGZ); then
        if [ "$layout" = standard ]; then
            available=available
        elif [ "$layout" = r3 ]; then
            if r3_binary=$(find_cd_file DRIVERS/VOODOO/R3/THDFX); then
                available=available-r3
            elif find_cd_file SOURCE/VOODOO/R3/THDFX.C >/dev/null &&
                 command -v mwcc >/dev/null && command -v mwldppc >/dev/null; then
                available=available-r3
            fi
        fi
    fi
    if [ "$action" = status ]; then
        if [ -d "$current" ] && [ ! -L "$current" ]; then echo installed
        else echo "$available"; fi
        exit 0
    fi
    if [ "$action" != remove ] && [ "$layout" = unsupported ]; then
        echo "Unsupported BeOS release for Voodoo." >&2
        exit 1
    fi
    if { [ "$action" = install ] || [ "$action" = upgrade ]; } && [ "$available" = unavailable ]; then
        echo "This Guest Tools CD does not contain the Voodoo tools required for this system." >&2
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

bridge_supported=yes
if [ "$component" = bridge ]; then
    case "$(uname -srm)" in
        "BeOS 1 BeBox"|"BeOS 4.0 BeBox")
            bridge_supported=no
            case "$action" in
                status)
                    if [ -f "$bridge_target" ]; then echo remove-only; else echo unavailable; fi
                    exit 0 ;;
                remove|disable-autostart) ;;
                *) echo "This Guest Daemon cannot run on this BeOS release." >&2; exit 1 ;;
            esac ;;
    esac
fi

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
published=no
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
        if [ "$published" = yes ]; then mv "$current" "$lock/failed" || return 1; fi
        for path in $installed; do rm -f "$(managed_path "$path")" || return 1; done
        for path in $removed; do
            mv -f "$lock/removed/$path" "$(managed_path "$path")" || return 1
        done
    fi
    rm -rf "$lock"
}
# The R3 shell can return the final cleanup command's status to Setup.
trap 'result=$?; trap - 0; cleanup || exit 1; exit "$result"' 0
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
    if [ "$bridge_supported" = yes ] && { [ "$action" = stop ] || [ "$action" = remove ]; }; then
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
    mv "$(managed_path "$1")" "$lock/removed/$1"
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

if [ "$component" = bbvideo ] && [ "$action" = rollback ]; then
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

driver=$lock/$member
if [ "$component" = voodoo ]; then
    if [ "$action" = install ]; then
        if [ -e "$current" ] || [ -L "$current" ]; then
            echo "Voodoo is already installed in $current." >&2
            exit 1
        fi
    elif [ ! -d "$current" ] || [ -L "$current" ]; then
        echo "No managed Voodoo installation was found." >&2
        exit 1
    fi
    if [ -L "$backup" ] || { [ -e "$backup" ] && [ ! -f "$backup/driver/thdfx" ]; }; then
        echo "Invalid Voodoo backup path." >&2
        exit 1
    fi
    if [ "$action" = remove ]; then
        # A pre-R3 installer may have put a standard driver on an R3 disk.
        layout=standard
        if [ -f "$current/r3" ]; then layout=r3; fi
    fi
    if [ "$action" = rollback ]; then
        driver=$backup
        if [ ! -f "$driver/driver/thdfx" ]; then
            echo "No previous Voodoo installation to restore." >&2
            exit 1
        fi
    elif [ "$action" = remove ] && [ -f "$current/driver/thdfx" ]; then
        driver=$current
    else
        if [ -z "$archive" ]; then
            echo "Insert a full Guest Tools disc to verify this installation." >&2
            exit 1
        fi
        gunzip -t "$archive"
        mkdir -p "$driver/driver" "$driver/lib/voodoo1" "$driver/opengl/lib" "$driver/tests/voodoo1"
        (cd "$lock" && gunzip -c "$archive" | tar xf - \
            "$member/LICENSE-3DFX.txt" "$member/opengl/COPYRIGHT-Mesa.txt" \
            "$member/driver/thdfx" "$member/lib/voodoo1/lib3DfxGlide2X.so" \
            "$member/opengl/lib/libMesaGL.so" "$member/opengl/lib/libMesaGLU.so" \
            "$member/opengl/lib/libGL.so" "$member/tests/voodoo1/glidereset" \
            "$member/opengl/voodoo") || exit 1
        if [ "$layout" = r3 ]; then
            rm "$driver/driver/thdfx"
            if [ -n "$r3_binary" ]; then
                cp "$r3_binary" "$driver/driver/thdfx"
            else
                source=$(find_cd_file SOURCE/VOODOO/R3/THDFX.C)
                lib=/boot/develop/lib/ppc
                cp "$source" "$lock/thdfx.c"
                (cd "$lock" && mwcc -c thdfx.c -I- -I. -O2 -o thdfx.o &&
                    mwldppc -o thdfx thdfx.o -nodefaults -export all -G "$lib/glue-noinit.a" "$lib/_KERNEL_")
                mv "$lock/thdfx" "$driver/driver/thdfx"
            fi
            touch "$driver/r3"
        fi
        if version=$(find_cd_file VERSION.TXT); then cp "$version" "$driver/version"; fi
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

copy_cd_source()
{
    if source=$(find_cd_file "$1"); then
        cp "$source" "$2"
        return $?
    fi
    echo "$1 is missing from the guest tools CD." >&2
    return 1
}

check_voodoo_layout()
{
    if [ "$layout" = r3 ]; then
        if [ -f "$1/r3" ]; then return; fi
    elif [ ! -f "$1/r3" ]; then
        return
    fi
    echo "The installed Voodoo layout is incompatible. Remove it before installing." >&2
    exit 1
}

remove_voodoo_files()
{
    check_voodoo_layout "$1"
    unchanged=yes
    if [ "$layout" = standard ] && { [ -e "$link" ] || [ -L "$link" ]; }; then
        if [ ! -L "$link" ] || ! cmp -s "$link" "$1/driver/thdfx"; then
            echo "The Voodoo device link has changed: $link" >&2
            exit 1
        fi
    fi
    while read -r source_path destination_path; do
        destination=$(managed_path "$destination_path")
        if [ ! -e "$destination" ] && [ ! -L "$destination" ]; then
            unchanged=no
            continue
        fi
        if [ -L "$destination" ] || ! cmp -s "$1/$source_path" "$destination"; then
            echo "An installed Voodoo file has changed: $destination" >&2
            exit 1
        fi
        if [ "$action" = upgrade ] && ! cmp -s "$driver/$source_path" "$destination"; then
            unchanged=no
        fi
    done < "$lock/voodoo-files"
    if [ "$action" = upgrade ] && [ "$unchanged" = yes ] &&
       { [ "$layout" = r3 ] || [ -L "$link" ]; } &&
       [ -f "$driver/version" ] && cmp -s "$driver/version" "$current/version"; then
        succeeded=yes
        echo "This Voodoo version is already installed."
        exit 0
    fi
    if [ "$layout" = standard ] && [ -L "$link" ]; then
        remove_installed_file add-ons/kernel/drivers/dev/thdfx
    fi
    while read -r source_path destination_path; do
        if [ -f "$(managed_path "$destination_path")" ]; then remove_installed_file "$destination_path"; fi
    done < "$lock/voodoo-files"
    remove_installed_file blink603-tools/voodoo
}

install_voodoo_files()
{
    check_voodoo_layout "$driver"
    if [ "$layout" = standard ]; then check_destination "$link"; fi
    while read -r source_path destination_path; do
        destination=$(managed_path "$destination_path")
        check_destination "$destination"
        if [ ! -f "$driver/$source_path" ] || [ -L "$driver/$source_path" ]; then
            echo "Invalid Voodoo file: $source_path" >&2
            exit 1
        fi
        mkdir -p "$(dirname "$destination")"
        installed="$destination_path $installed"
        copy_preserving_metadata "$driver/$source_path" "$destination"
        chmod 755 "$destination"
    done < "$lock/voodoo-files"
    if [ "$layout" = standard ]; then
        mkdir -p "$(dirname "$link")"
        ln -s ../bin/thdfx "$link"
        installed="add-ons/kernel/drivers/dev/thdfx $installed"
    fi
    mv "$driver" "$current"
    published=yes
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
        link=$config/add-ons/kernel/drivers/dev/thdfx
        if [ "$layout" = r3 ]; then
            echo "driver/thdfx r3-thdfx" > "$lock/voodoo-files"
        else
            echo "driver/thdfx add-ons/kernel/drivers/bin/thdfx" > "$lock/voodoo-files"
        fi
        cat >> "$lock/voodoo-files" <<'EOF'
lib/voodoo1/lib3DfxGlide2X.so lib/lib3DfxGlide2X.so
opengl/lib/libMesaGL.so lib/libMesaGL.so
opengl/lib/libMesaGLU.so lib/libMesaGLU.so
opengl/lib/libGL.so lib/voodoo/libGL.so
tests/voodoo1/glidereset bin/glidereset
opengl/voodoo bin/voodoo
EOF
        if [ "$action" = remove ]; then
            remove_voodoo_files "$driver"
            if [ -d "$backup" ]; then remove_installed_file blink603-tools/voodoo.previous; fi
            succeeded=yes
            echo "Voodoo removed. Shut down BeOS and disable the Voodoo accelerator."
            exit 0
        fi
        previous_install=$lock/removed/blink603-tools/voodoo
        if [ "$action" = upgrade ] && [ ! -f "$current/driver/thdfx" ]; then
            # Early discs moved the payload into place. Verify against the
            # original upstream archive and retain its files for rollback.
            check_voodoo_layout "$current"
            previous_install=$lock/legacy
            cp -R "$driver" "$previous_install"
            rm -f "$previous_install/version"
            remove_voodoo_files "$previous_install"
        elif [ "$action" != install ]; then
            remove_voodoo_files "$current"
        fi
        install_voodoo_files
        if [ "$action" = upgrade ]; then
            if [ -d "$backup" ]; then remove_installed_file blink603-tools/voodoo.previous; fi
            mv "$previous_install" "$backup"
        fi
        ;;
esac

succeeded=yes
echo "$component installed. Restart the guest with the matching device enabled."
