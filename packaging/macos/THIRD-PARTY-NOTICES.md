# Third-Party Notices for Blink603

Blink603’s original code uses the MIT License. Third-party components retain
their own copyright notices and license terms. [Blink603 license](LICENSE)

## Code and assets in Blink603

- The Hobbit backend and the S3 Vision864 implementation include work from
  the BeBox emulator authors. [BeBox license](BeBox-MIT.txt) · [BeBox source](https://github.com/johnrash/bebox)
- The UI embeds glyphs rasterized from Atkinson Hyperlegible by the Braille
  Institute of America. [Font license](Atkinson-Hyperlegible-OFL.txt) · [Font project](https://www.brailleinstitute.org/freefont/)

## Runtime libraries

The runtime libraries are in `Contents/Frameworks`. The Monterey build
uses sdl2-compat, SDL3, libslirp, and GLib with proxy-libintl.

| Library | Copyright and license text | Upstream source |
| --- | --- | --- |
| SDL2 | [License](SDL2.txt) | [SDL2 source](https://github.com/libsdl-org/SDL/tree/SDL2) |
| sdl2-compat | [License](sdl2-compat.txt) | [sdl2-compat source](https://github.com/libsdl-org/sdl2-compat) |
| SDL3 | [License](SDL3.txt) | [SDL3 source](https://github.com/libsdl-org/SDL) |
| libslirp | [License](libslirp-LICENSE.txt), [copyright](libslirp-COPYRIGHT.txt) | [libslirp source](https://gitlab.freedesktop.org/slirp/libslirp) |
| GLib and GNU gettext’s libintl | [LGPL 2.1](LGPL-2.1.txt). Copyright notices appear in the upstream source files. | [GLib releases](https://download.gnome.org/sources/glib/), [GNU gettext releases](https://ftp.gnu.org/gnu/gettext/) |
| proxy-libintl | Copyright © 2008 Tor Lillqvist. [LGPL 2 or later](proxy-libintl-COPYING.txt). | [proxy-libintl 0.5](https://github.com/frida/proxy-libintl/tree/0.5) |
| PCRE2, including SLJIT | [License](PCRE2-LICENCE.md) | [PCRE2 source](https://github.com/PCRE2Project/pcre2) |

The Monterey build uses [GLib 2.90.2](https://download.gnome.org/sources/glib/2.90/glib-2.90.2.tar.xz)
with the bundled [macOS pipe2 detection patch](glib-macos-pipe2.patch).
