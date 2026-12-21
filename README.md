# whtp203e-cups

Open-source CUPS driver for the **Westinghouse WHTP203e** 203 dpi direct thermal label printer
(TSPL2 over USB). It consists of a raster filter (`rastertowhtspl`), a PPD and a USB quirks file.
It accepts the same options as the vendor's proprietary filter, so existing queues and saved
options keep working. Its output matches the vendor filter byte for byte, except where it fixes
the vendor bugs listed under [Differences from the vendor filter](#differences-from-the-vendor-filter).

## Provenance

Clean-room implementation. The code was written only from a behavioral specification
(`docs/SPEC.md`) and recorded black-box input/output vectors (`tests/vectors/`). No vendor code,
binaries or PPDs were read, disassembled or copied. Unlike the vendor filter, this one writes
**no debug images, log files or any other files**: only the print job to stdout and CUPS
messages to stderr.

## Differences from the vendor filter

- `SET RIBBON ON`/`OFF` ends with CRLF. The vendor filter leaves it unterminated, so it runs
  into the following `OFFSET` command.
- Each `HalftoneType` choice applies the algorithm it names. The vendor filter shifts them by
  one: `FloydSteinberg` gives ordered 4x4 dithering, `Ordered` gives Burkes, and so on up to
  `StevensonArce`, which gives a Bayer threshold matrix; real Floyd-Steinberg is unreachable.
- `DENSITY` (the Darkness option) is always sent. The vendor filter drops it together with
  `SPEED` when PrintSpeed is `Normal`, so Darkness was ignored with that setting.
- PaperType `LabelGaps` or `LabelMark` with GapsHeight 0 sends no `GAP`/`BLINE` command and
  keeps the printer's current gap setting, with a warning in the job log. The vendor filter
  sends `GAP 0, 0`, which switches the printer to continuous media.
- Printer status reporting (see below). The vendor filter reports nothing and its USB quirk
  makes the link unidirectional.

## Build and install

Dependencies: `gcc`, `make`, CUPS development headers (`cups-devel` on Fedora,
`libcups2-dev` on Debian/Ubuntu), and `python3` for `make check`.

```sh
make
make check          # runs all acceptance vectors
sudo make install   # PREFIX=..., DESTDIR=... are honored
```

Installed files: `$(cups_serverbin)/filter/rastertowhtspl`,
`$(cups_datadir)/model/westinghouse/Westinghouse-WHTP203e.ppd`, `$(cups_datadir)/usb/whtp203e`.

Add a printer (find the URI with `lpinfo -v`):

```sh
sudo lpadmin -p WHTP203e -E -v usb://Westinghouse/WHTP203e -m westinghouse/Westinghouse-WHTP203e.ppd
```

## Packages

Debian, Alpine and Nix build the checkout they sit in. Arch and Gentoo fetch the release's git
tag (`v<version>`), and the RPM downloads the release tarball.

| Distribution | Files | Build |
|---|---|---|
| Debian, Ubuntu | `debian/` | `dpkg-buildpackage -us -uc -b` (package `printer-driver-whtp203e`) |
| Fedora, openSUSE | `packaging/rpm/whtp203e-cups.spec` | `mkdir -p "$(rpm --eval %_sourcedir)"`, then `rpmbuild -bb --undefine=_disable_source_fetch packaging/rpm/whtp203e-cups.spec` |
| Arch Linux | `packaging/arch/PKGBUILD` | `makepkg -si` in `packaging/arch/` |
| Alpine | `packaging/alpine/APKBUILD` | `abuild -r` in `packaging/alpine/` |
| Gentoo | `packaging/gentoo/` (overlay layout) | copy `net-print/whtp203e-cups` into an overlay, `emerge net-print/whtp203e-cups` |
| Nix, NixOS | `flake.nix`, `packaging/nix/package.nix` | `nix build github:Joseph-DiGiovanni/whtp203e-cups` |

The flake provides `packages.<system>.default`, `overlays.default` (adds `pkgs.whtp203e-cups`) and
`nixosModules.default`, which adds the driver to CUPS. On NixOS:

```nix
{
  inputs.whtp203e-cups.url = "github:Joseph-DiGiovanni/whtp203e-cups";

  outputs = { nixpkgs, whtp203e-cups, ... }: {
    nixosConfigurations.myhost = nixpkgs.lib.nixosSystem {
      modules = [
        whtp203e-cups.nixosModules.default
        { services.printing.enable = true; }
        ./configuration.nix
      ];
    };
  };
}
```

Without flakes: `nix-build -E 'with import <nixpkgs> {}; callPackage ./packaging/nix/package.nix {}'`
in the checkout.

## USB quirks

`usb-quirks/whtp203e` tells the CUPS USB backend to use `no-reattach soft-reset unidir` for
vendor IDs 0x2D84 and 0x2D37, as the vendor installer does. The WHTP203e itself (0x2D84:0xDBE5)
gets `no-reattach soft-reset` without `unidir`, so its replies reach the filter.

## Printer status

When the CUPS USB backend reports a bidirectional link, the filter asks the printer for its
status (the ZPL host status query `~HS`, which this firmware answers; it ignores the TSPL
`ESC !?` query) before and after each job. It sets or clears these printer-state-reasons,
shown in the CUPS web interface and `lpstat -p`:

| Printer condition | printer-state-reasons |
|---|---|
| Out of labels | `media-empty-error` |
| Print head open | `cover-open-error` |
| Out of ribbon | `marker-supply-empty-error` |

The job still goes to the printer. With the print head open, the printer holds the job; after
closing the head, press the feed button and it prints on the next label. The printer only
notices it is out of labels after it tries to feed. Without a bidirectional link, or if the
printer doesn't answer within 2 seconds, the filter carries on without status.

## Options

| Option | Choices (default in bold) |
|---|---|
| PageSize | w2h4, w4h4, **w4h6**, Custom.WxH (up to 306.14 x 6480 pt) |
| Resolution | **203dpi** |
| MediaMethod | **Normal**, Direct, Transfer |
| PaperType | **Normal**, LabelGaps, LabelMark, Continue |
| GapsHeight | 0 to 10 mm, **3** |
| PostAction | Normal, None, **TearOff**, PeelOff, Cut, PartialCut |
| Occurrence | **Every**, Copies, Job, Specified (no effect) |
| Brightness | -50 to 50 in steps of 10, **0** |
| HalftoneType | **None**, FloydSteinberg, Ordered, Burkes, Stucki, JarvisJudiceNinke, Sierra, StevensonArce |
| Origin | **Default**, Rotation180 |
| MirrorImage / NegativeImage | True, **False** |
| PrintSpeed | Normal, 2 to 6 in/s, **6** |
| Darkness | 0 to 15, **8** |

Example: `lp -d WHTP203e -o PaperType=LabelGaps -o Darkness=10 label.pdf`

## License

MIT, see `LICENSE`.
