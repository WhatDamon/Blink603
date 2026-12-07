Blink603 for Linux
==================

Run ./bin/blink603 from the extracted folder. The archive uses system
libraries. See the Actions run summary for the target distribution and SDL
version and use ldd bin/blink603 to identify missing shared libraries.

Keep bin/ and share/ in the same parent directory. For an application menu
entry, install both trees under a prefix such as ~/.local, make sure its bin
directory is on PATH, and use the desktop's normal application menu.

In a running PowerPC instance, choose Machine menu > Guest Tools >
Install Guest Tools... > Use Disc. In BeOS, mount BLINK603_TOOLS and open SETUP.

Licenses and credits are in share/doc/blink603. The disc's distribution notice
is in share/blink603/guest-tools/NOTICE.txt.
