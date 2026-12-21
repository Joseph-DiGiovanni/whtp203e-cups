# Westinghouse WHTP203e: CUPS raster to TSPL filter, behavioral specification

Status: written from black-box observation of the vendor's CUPS filter (`printer-driver-westinghouse` 3.13.13,
filter used by its PPD: TSPL2 variant). It describes **what goes in and what comes out**. It contains no vendor
source code. A conforming implementation must produce **byte-identical stdout** and the same exit status as the
vendor filter for the same input, PPD options and environment. The directory `vectors/` contains recorded
input/output pairs that are the acceptance test (see section 9).

This document describes the vendor filter. The driver deliberately fixes some vendor bugs; README.md lists
them under "Differences from the vendor filter", and the vectors in `tests/vectors/` include those fixes.

## 1. Device facts

| Item | Value |
|---|---|
| Printer | Westinghouse WHTP203e, direct thermal label printer, 203 dpi (8 dots/mm) |
| Max print width | 306.14 pt = 108 mm = 863 dots at 203 dpi |
| Max media length | 6480 pt (90 in) |
| Command language | TSPL2 (TSC-style), sent raw over USB printer class (interface class 7, protocol 2 bidirectional) |
| USB IDs seen | vendor 0x2D84 product 0xDBE5 (this unit). Vendor installer also lists vendor 0x2D37 for sibling models |
| IEEE-1284 Device ID (for PPD `*1284DeviceID`) | `MFG:Westinghouse;CMD:TSPL2;MDL:WHTP203e;CLS:PRINTER;` |
| CUPS USB quirks the vendor adds to `/usr/share/cups/usb/org.cups.usb-quirks` | `0x2D37 no-reattach soft-reset unidir` and `0x2D84 no-reattach soft-reset unidir` (vendor-wide rules) |

## 2. Filter invocation (standard CUPS filter interface)

`filter job-id user title copies options [file]`

- Fewer than 5 arguments after the program name (argc < 6): print a usage text to stderr, exit **1**, no stdout.
- argv[6] present: open it read-only. If that fails: stderr `ERROR: Unable to open raster file - ` (exact text not
  required), exit **1**, no stdout. If absent: read the raster from stdin.
- `copies` (argv[4]) is **ignored**. Copies come from the raster page header (`NumCopies`), see 6.
- Output goes to stdout. Messages go to stderr using CUPS conventions (`DEBUG:`, `ERROR:` prefixes). stderr text does not need to match the vendor filter.
- The filter must not write any other file. (The vendor filter writes a copy of every page as a BMP to
  `/tmp/prnimg_*.bmp` and a debug file `/tmp/xxxxx.log`, and its installer adds a root cron job that moves them to
  `/var/log/prnlog`. That is a privacy leak and is explicitly NOT part of this spec.)

## 3. Option resolution

1. Open the PPD named by the `PPD` environment variable (`ppdOpenFile(getenv("PPD"))`), `ppdMarkDefaults`.
2. Parse argv[5] with `cupsParseOptions` and apply with `cupsMarkOptions`.
3. For each keyword below take the **marked choice string** (`ppdFindMarkedChoice(ppd, keyword)->choice`).
   If there is no PPD, or the option or marked choice does not exist, use the fallback.

| Keyword | Type | Fallback |
|---|---|---|
| PageSize | string | "" |
| Resolution | string (read, unused) | "" |
| MediaMethod | string | "" |
| PaperType | string | "" |
| GapsHeight | int (`atoi`) | 0 |
| PostAction | string | "" |
| Occurrence | string (read, **unused**) | "" |
| Origin | string | "" |
| HalftoneType | string to index, see 5.3 | index 0 |
| MirrorImage | bool | false |
| NegativeImage | bool | false |
| PrintSpeed | string | "" |
| Darkness | int (`atoi`) | 0 |
| Brightness | int (`atoi`) | 0 |

Bool parsing: case-insensitive `true` or `yes` gives 1; case-insensitive `false` or `no` gives 0; anything else gives
`atoi(value) != 0`.

String comparisons in section 6 are **substring tests** (`strstr(value, "X") != NULL`), in the order given.

### 3.1 Page-size validation (once per job, before any output)

Look up the PageSize choice with `ppdPageSize(ppd, choice)` (this also resolves `Custom.WxH` sizes marked by
`cupsMarkOptions`). Width and length in points are multiplied by **0.3528** to get mm. If the lookup fails, both
are 0. If `width_mm <= 1e-6` or `height_mm <= 1e-6`: stderr
`ERROR: Paper size must not less than 1.0 : (<w>, <h>)`, exit **1**, **nothing on stdout**.
(So running without a `PPD` environment variable always ends here.)

These PPD-derived mm values are used only for this check. The `SIZE` command uses the raster dimensions (section 6).

## 4. Job output structure

```
<64 bytes of 0x0A>                      once per job, right after the validation of 3.1 passes
for each page in the raster stream:
    <page setup commands>                section 6
    CLS\r\n
    BITMAP 0,0,<wb>,<h>,0,<bitmap bytes>
    \r\n
    PRINT 1,<NumCopies>\r\n
```

Nothing is written after the last page (no trailer, no EOJ). A raster stream with zero pages produces only the 64
newline bytes and exit status 0.

### 4.1 Page loop and termination

Read pages with libcups (`cupsRasterOpen(fd, CUPS_RASTER_READ)`, `cupsRasterReadHeader2`, `cupsRasterReadPixels`
for the whole page, `cupsBytesPerLine * cupsHeight` bytes in one call). For each header:

1. If `cupsRasterReadHeader2` fails, the job ends normally: exit **0**.
2. If `cupsBitsPerPixel != 8`: stderr `ERROR:Unsupported bits per pixel : <n> ! Requires 8 bits per pixel!`,
   exit **1**. Output already written (the 64 newlines and earlier pages) stays.
3. If `cupsHeight == 0` or `cupsBytesPerLine == 0`, the job ends normally: exit **0** (later pages are ignored).
4. Emit the page setup (section 6) and `CLS\r\n`.
5. Read the pixels. If that read fails, go to step 1 for the next header without emitting BITMAP/PRINT for this page.
6. Run the image pipeline (section 5) and emit BITMAP, `\r\n`, PRINT.

`cupsColorSpace`, `cupsBitsPerColor`, `cupsColorOrder` and the rest are not checked. Only `cupsBitsPerPixel` is checked. The PPD requests
`cupsColorSpace 3` (CUPS_CSPACE_K: 0 = no ink, 255 = full ink) at 8 bits, so in practice a pixel value **v** is
an ink amount.

## 5. Image pipeline (per page)

Input: `W = cupsWidth`, `H = cupsHeight`, 8-bit values `v(x, y)`, row-major, stride `cupsBytesPerLine` (equal to W
for 8-bit rasters; implementations may assume `cupsBytesPerLine == W`).

### 5.1 Brightness

`off = trunc_toward_zero(Brightness * 128 / 100)` using C integer arithmetic (for example +50 gives 64, +10 gives 12, -50 gives -64).
If `off != 0`, every byte becomes `clamp(v - off, 0, 255)`. (Positive Brightness removes ink and the label gets lighter.)

### 5.2 Mirror

If MirrorImage: reverse each row horizontally (`v'(x, y) = v(W-1-x, y)`). Applied after brightness and before halftoning.

### 5.3 Halftoning: HalftoneType string to algorithm

The HalftoneType choice string is looked up **exactly** (case-sensitive `strcmp`) in this table; not found → index 0.
The vendor mapping is shifted by one relative to the names. This must be reproduced:

| HalftoneType choice | index | algorithm actually applied |
|---|---|---|
| None | 0 | A0 threshold |
| FloydSteinberg | 1 | A1 ordered 4x4 (Floyd-Steinberg is not reachable) |
| Ordered | 2 | A2 Burkes error diffusion |
| Burkes | 3 | A3 Stucki error diffusion |
| Stucki | 4 | A4 Jarvis-Judice-Ninke error diffusion |
| JarvisJudiceNinke | 5 | A5 Sierra (3-row) error diffusion |
| Sierra | 6 | A6 Stevenson-Arce error diffusion |
| StevensonArce | 7 | A7 Bayer threshold matrix |

Every algorithm maps each pixel to `q(x, y)` in {0, 1}. Roughly, q = 1 means "dark enough to print".

**A0 threshold:** `q = (v > 128)`.

**A1 ordered 4x4:** with `M = [[0,8,2,10],[12,4,14,6],[3,11,1,9],[15,7,13,5]]` indexed `M[y & 3][x & 3]`:
`d = (v * 16) / 255` (integer), `m = d % 16`, `o = d / 16`.
`q = o + (M[y&3][x&3] < m ? 1 : 0)`. (For v = 255: d = 16, o = 1, m = 0, so q = 1. For v < 255: q = (M < m).)

**A7 Bayer:** `q = (v > T[y % 4][x % 4])` with
`T = [[0,192,48,240],[128,64,176,112],[32,224,16,208],[160,96,144,80]]`.

**A2 to A6, error diffusion.** Shared rules:
- Work on a copy of the page as integers in 0..255, modified in place.
- Scan rows top to bottom (y = 0 is the first raster row). Within a row scan left to right. Every row goes the same
  direction (no serpentine).
- At each pixel, `L` = current working value. If `L > 128`: `q = 1`, `err = L - 255`. Otherwise `q = 0`, `err = L`.
- For each kernel entry `(dx, dy, c)` whose target `(x+dx, y+dy)` lies inside the page:
  `work[target] = clamp(work[target] + trunc_toward_zero(err * c / S), 0, 255)`.
  The clamp happens on every update. Targets outside the page are skipped. `err*c/S` is C integer division (truncates toward zero, also for negative err).

Kernels, as (dx, dy): c, with divisor S:

- **A2 Burkes**, S = 32: (1,0):8 (2,0):4 / (-2,1):2 (-1,1):4 (0,1):8 (1,1):4 (2,1):2
- **A3 Stucki**, S = 42: (1,0):8 (2,0):4 / (-2,1):2 (-1,1):4 (0,1):8 (1,1):4 (2,1):2 / (-2,2):1 (-1,2):2 (0,2):4 (1,2):2 (2,2):1
- **A4 Jarvis-Judice-Ninke**, S = 48: (1,0):7 (2,0):5 / (-2,1):3 (-1,1):5 (0,1):7 (1,1):5 (2,1):3 / (-2,2):1 (-1,2):3 (0,2):5 (1,2):3 (2,2):1
- **A5 Sierra**, S = 32: (1,0):5 (2,0):3 / (-2,1):2 (-1,1):4 (0,1):5 (1,1):4 (2,1):2 / (-1,2):2 (0,2):3 (1,2):2
- **A6 Stevenson-Arce**, S = 200: (2,0):32 / (-3,1):12 (-1,1):26 (1,1):30 (3,1):16 / (-2,2):12 (0,2):26 (2,2):12 / (-3,3):5 (-1,3):12 (1,3):12 (3,3):5

### 5.4 Negative and bit packing

`bit(x, y) = (q(x, y) == 0) XOR NegativeImage`.

Each row is packed MSB-first into `wb = (W + 7) / 8` bytes: pixel x goes to byte `x / 8`, bit `0x80 >> (x % 8)`.
Padding bits past W in the last byte of a row are **1**, and NegativeImage does not change them.
Rows are written top to bottom with no separators. Total bitmap size: `wb * H` bytes.

So a TSPL bit of 0 marks a dot to burn and 1 marks a blank dot (TSPL BITMAP convention), and full-ink raster
pixels (v = 255) come out as 0 bits.

## 6. Page setup commands (emitted for **every** page, in this order)

All numbers formatted with C `printf`. `%.1f` arguments are C `float` values promoted to double.

1. **SIZE**: `SIZE %.1f mm, %.1f mm\r\n` with
   `w = (float)(cupsWidth * 25.4 / HWResolution[0])`, `h = (float)(cupsHeight * 25.4 / HWResolution[1])`
   (computed in double, then stored as float). Example: 812 x 1218 at 203 dpi gives `SIZE 101.6 mm, 152.4 mm`.
2. **GAP / BLINE** from PaperType `p` and `g = (float)GapsHeight`:
   - p contains `Normal`: nothing.
   - else if p contains `Continue`, or `g <= 1e-6`: `GAP 0, 0\r\n`
   - else if p contains `LabelGaps`: `GAP %.1f mm, %.1f mm\r\n` with (g, 0.0), e.g. `GAP 3.0 mm, 0.0 mm`
   - else if p contains `LabelMark`: `BLINE %.1f mm, %.1f mm\r\n` with (g, 0.0)
   - else: nothing.
3. `REFERENCE 0,0\r\n`
4. **DIRECTION**: `DIRECTION 1,0\r\n` if Origin contains `Rotation180`, else `DIRECTION 0,0\r\n`.
   (The raster is not rotated by the filter. The printer rotates.)
5. **SPEED / DENSITY** from PrintSpeed string `s`:
   - s contains `Normal`: nothing (and no DENSITY either).
   - else if `atof(s) > 1e-15`: `SPEED <s>\r\n` (s copied verbatim), then `DENSITY <Darkness as %d>\r\n`.
   - else: nothing.
6. **RIBBON** from MediaMethod `m`: m contains `Direct` gives `SET RIBBON OFF`; else m contains `Transfer` gives
   `SET RIBBON ON`; else nothing. **There is no line terminator after this command**, so the next command (OFFSET)
   follows on the same line, e.g. `SET RIBBON OFFOFFSET 0.0 mm\r\n`. The vendor filter does this and it must be
   reproduced for byte compatibility.
7. `OFFSET 0.0 mm\r\n` (always 0.0)
8. **Post-print action** from PostAction `a`, checked in this order:
   - a contains `Normal` or `None`: `SET TEAR OFF\r\n` `SET PEEL OFF\r\n` `SET CUTTER OFF\r\n`
   - a contains `TearOff`: `SET TEAR ON\r\n` `SET PEEL OFF\r\n` `SET CUTTER OFF\r\n`
   - a contains `PeelOff`: `SET TEAR OFF\r\n` `SET PEEL ON\r\n` `SET CUTTER OFF\r\n`
   - a contains `Cut` (includes `PartialCut`): `SET TEAR OFF\r\n` `SET PEEL OFF\r\n` `SET CUTTER ON\r\n`
   - else: nothing.

Then `CLS\r\n`, then `BITMAP 0,0,<wb>,<H>,0,` followed directly by the `wb*H` bitmap bytes, then `\r\n`, then
`PRINT 1,<NumCopies as %u>\r\n` (NumCopies from the page header, unmodified, so 0 prints as `PRINT 1,0`).

Example (defaults of the PPD in section 7, 4x6 page):
```
SIZE 101.6 mm, 152.4 mm\r\nREFERENCE 0,0\r\nDIRECTION 0,0\r\nSPEED 6\r\nDENSITY 8\r\nOFFSET 0.0 mm\r\n
SET TEAR ON\r\nSET PEEL OFF\r\nSET CUTTER OFF\r\nCLS\r\nBITMAP 0,0,102,1218,0,<124236 bytes>\r\nPRINT 1,1\r\n
```

## 7. PPD interface (options the filter understands, with the vendor defaults)

The replacement PPD must be written from scratch, but it has to expose the same keywords, choice names and defaults.
Then existing queues, saved `lpoptions` and job options keep working.

General: PPD 4.3, `*ColorDevice: False`, `*DefaultColorSpace: Gray`, `*cupsManualCopies: False`,
`*HWMargins: 0 0 0 0`, `*MaxMediaWidth: "306.14"`, `*MaxMediaHeight: "6480.0"`, custom page sizes enabled
(width 1 to 306.14 pt, height 1 to 6480 pt, `*RequiresPageRegion All: True`), `*1284DeviceID` as in section 1,
Manufacturer `Westinghouse`, ModelName/NickName `WHTP203e`.

| Keyword (UI) | Choices (display text) | Default | Notes |
|---|---|---|---|
| PageSize / PageRegion (PickOne) | `w2h4` (2 x 4 in, 144x288 pt), `w4h4` (4 x 4 in, 288x288), `w4h6` (4 x 6 in, 288x432) | w4h6 | ImageableArea = full page; plus Custom |
| Resolution (PickOne) | `203dpi` | 203dpi | code must set `HWResolution[203 203]`, `cupsBitsPerColor 8`, `cupsColorSpace 3` (K), `cupsRowCount 8`, `cupsRowFeed 0`, `cupsRowStep 0` |
| MediaMethod | `Normal` (use printer setting), `Direct` (direct thermal), `Transfer` (thermal transfer) | Normal | |
| PaperType | `Normal` (use printer setting), `LabelGaps` (label with gaps), `LabelMark` (label with black mark), `Continue` (continuous) | Normal | |
| GapsHeight | `0`..`10` (mm; vendor displays inch equivalents 0, 0.039 … 0.394 in) | 3 | |
| PostAction | `Normal`, `None`, `TearOff`, `PeelOff`, `Cut`, `PartialCut` | TearOff | |
| Occurrence | `Every`, `Copies`, `Job`, `Specified` | Every | no effect on output |
| Brightness | `50`,`40`,`30`,`20`,`10`,`0`,`-10`,`-20`,`-30`,`-40`,`-50` | 0 | |
| HalftoneType | `None`, `FloydSteinberg`, `Ordered`, `Burkes`, `Stucki`, `JarvisJudiceNinke`, `Sierra`, `StevensonArce` | None | see 5.3 for the actual algorithms |
| Origin | `Default` (default up), `Rotation180` | Default | |
| MirrorImage (Boolean) | `True`, `False` | False | |
| NegativeImage (Boolean) | `True`, `False` | False | |
| PrintSpeed | `Normal` (use printer setting), `2`..`6` (in/s) | 6 | |
| Darkness | `0`..`15` | 8 | |

The option code strings (other than PageSize/PageRegion/Resolution) are empty (`""` or `"%%"`); the filter reads the
marked choices itself.

## 8. Notes on print quality (why the CUPS generic Zebra ZPL driver looks worse)

With the defaults above the job is rasterized at 203x203 dpi in 8-bit K. The filter then hard-thresholds it at
v > 128 (HalftoneType None), so text and barcode edges stay sharp and are not dithered.

## 9. Acceptance vectors (`vectors/`)

`vectors/manifest.json` lists the cases: `name`, `options` (argv[5]), `use_ppd`, `expected_exit`, `note`.
For each case `vectors/<name>.ras` is the raster fed to the filter as argv[6], and `vectors/<name>.out` is the exact
expected stdout. Run the filter as

```
PPD=<the replacement PPD>  filter 1 user title 1 "<options>" vectors/<name>.ras
```

with `PPD` **unset** when `use_ppd` is false. Stdout must equal `<name>.out` byte for byte, and the exit status must
equal `expected_exit`. The rasters are little-endian uncompressed CUPS raster v3 (`3SaR` sync word, 1796-byte
`cups_page_header2_t`, then `cupsBytesPerLine*cupsHeight` pixel bytes per page). The test images are synthetic.
