# Reference Book Inventory

Location: `%USERPROFILE%\Documents\reference-books` (read-only; nothing was modified).

Metadata comes from a read-only byte scan of each PDF (`/Title`, `/Author`, `/Producer`, page-tree `/Count`). Page counts marked † are the largest `/Count` found and may be a sub-tree; the PDF may have more pages.

| # | File | Size | Pages | Identified as | Read status | Authority for QNX 8 facts |
|---|---|---|---|---|---|---|
| B1 | `O'Reilly-programming embedded systems in C and C++.pdf` | 0.99 MB | 187 | M. Barr, *Programming Embedded Systems in C and C++*, O'Reilly, 1999 | **Read in full** | General practice only (tier 5) |
| B2 | `qnx_Users_Guide.pdf` | 4.2 MB | 44 | QNX SDK for Apps and Media 1.1 *User's Guide*, QNX Software Systems, 2015 | **Read in full** | Low: a 2015 multimedia-SDK app tour, not the QNX 8.0 OS guide. No kernel, interrupt or driver content |
| B3 | `Embedded Systems Architecture - A Comprehensive Guide- T. Noergaard (Newnes, 2005).pdf` | 7.97 MB | 657 | T. Noergaard, *Embedded Systems Architecture*, Newnes, 2005 | **Not read** (tooling, see below) | tier 5 |
| B4 | `embedded_linux.pdf` | 4.46 MB | 464 | K. Yaghmour, *Building Embedded Linux Systems* (author from PDF metadata; title inferred) | **Not read** | Linux, so **not** a QNX authority (directive: never import Linux APIs) |
| B5 | `Elecia White - O'Reilly Making Embedded Systems (2011).pdf` | 13.4 MB | 314† | E. White, *Making Embedded Systems*, O'Reilly, 2011 | **Not read** | tier 5 |
| B6 | `realtime concept for embedded systems.pdf` | 18.6 MB | 31† | Q. Li & C. Yao, *Real-Time Concepts for Embedded Systems* (scanned; ABBYY FineReader OCR) | **Not read** | tier 5 |

## Why B3–B6 were not read
- The PDF reader available here renders large or page-ranged PDFs through `pdftoppm`, which is not installed.
- No other PDF text extractor exists on the host.
- Installing `pypdf` was refused by the session permission policy, and Claude did not try to get around it.
- B1 and B2 are small enough to be read whole.

**To read B3–B6:** install Poppler (`pdftoppm`) yourself, or approve a Python PDF library. Then extend BOOK_KNOWLEDGE.md.

**Re-checked 2026-12-14:**
- Host: still no `pdftoppm`, `pdftotext`, `mutool`, `qpdf` or `gs`. The Read tool still reports "pdftoppm is not installed" for a 3-page range of B3.
- Target: no PDF tools, though `python3` exists.
- Copying the books to the Pi, or writing a home-made PDF parser, was **not** done. Either would sidestep the refused library install.

**Re-checked after the power-loss recovery (2026-12-14):** no PDF library in either Python (`pypdf`, `PyPDF2`, `fitz`, `pdfminer`, `pdfplumber` all absent on the host and the Pi). B3–B6 remain **Not read**.

No knowledge is attributed to B3–B6 anywhere in this repository.

## RC1 update (2026-12-15): partial, page-level reading of B3, B5 and B6

**Method:** Windows' built-in WinRT PDF renderer (`Windows.Data.Pdf`, part of the OS, nothing installed) rendered individual pages to PNG in the session scratchpad. The Read tool then read each image. The books were not modified, not copied to the Pi, and not parsed by home-made code. The rendering script is `render_pdf.ps1` in the session scratchpad; it is not part of the repository.

| ID | What was actually read (PDF page index → printed page) | Status |
|---|---|---|
| B3 | Contents pp. vii–viii; §8.1 "Device Drivers for Interrupt-Handling", printed pp. 315, 316, 319 (PDF offset +14) | **Partially read**: about 5 pages of 657 |
| B4 | Nothing. It is a Linux book; the directive forbids importing Linux APIs | **Not read (deliberately)** |
| B5 | Contents pp. vi–viii; ch. 5 pp. 114–116 (race conditions, priority inversion, state machines), pp. 137–138 (when and how not to use interrupts, system tick), pp. 143–144 (watchdog); ch. 6 pp. 188–189 (version and checksum stored data) | **Partially read**: about 13 pages of 314 |
| B6 | Pages 4, 11 and 30 of 31. **The file is only a 31-page excerpt:** front matter, preface and chapter 1 up to printed page 18. It does not contain the chapters on interrupts or RTOS objects | **Partially read; the file itself is incomplete** |

No claim is made that any of B3–B6 was read in full. Facts taken from these pages are K30–K38 in BOOK_KNOWLEDGE.md.

## RC2 update (2026-12-15): further targeted pages of B5

Rendered page by page with the Windows PDF renderer (no new library installed). Pages read: ch. 6 printed pp. 182, 183, 185 (circular buffers, the wrap arithmetic, hardware FIFOs); ch. 7 p. 210 ("Dangerous time: erase and program"); ch. 10 pp. 295–296 (interrupt-driven main loop, processor watchdog). The table of contents pp. viii–ix was re-read to locate them.

| Book | Pages read so far (all sessions) | Status |
|---|---|---|
| B5 | About 20 of 314: contents; pp. 114–116, 137–138, 143–144, 182–183, 185, 188–189, 210, 295–296 | **Partially read** |
| B3 | Unchanged (about 5 of 657) | **Partially read** |
| B6 | Unchanged (31-page excerpt) | **Partially read; the file is incomplete** |

Facts from the RC2 pages are K39–K45 in BOOK_KNOWLEDGE.md. Topics the directive listed that these books did **not** supply from pages actually read: scheduling theory beyond the tick (K34) and fault recovery beyond watchdogs (K35, K43). Those parts of the design rest on measurement and on the installed QNX headers, not on books.
