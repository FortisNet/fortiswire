# FortisWire research paper

[Read the 28-page PDF](FortisWire.pdf) · [LaTeX source](FortisWire.tex) · [Numerical exhibits](measurements.tex) · [Analysis code](analyse.py)

**FortisWire: A High-Speed VPN Protocol for Linux** compares FortisWire Standalone (app), FortisWire Kernel and native WireGuard. The summary uses matched ARM64 boots. Figure 1 and Tables 1–6 and 9 separate the LinuxKit app measurements from the ARM64 kernel measurements. Pages 1–2 introduce the four-packet example and the performance charts. Sections 1–10 cover design and measurement. Sections 11–14 present the [proofs](proofs.tex) and [throughput analysis](performance.tex). Sections 15–19 cover [packet processing](architecture.tex) and the [test matrix](matrix/README.md). Sections 20–22 compare [WireGuard implementations and research](wireguard-studies.tex). The [controlled follow-up](crossover.tex) measures the effect of packing. The [receive drain section](receive-drain.tex) on pages 17–20 covers the deployed client and gateway loops: why one record per wakeup is expensive, the budget rule, a two-term cost model with its Amdahl ceiling, the least-squares fit in Table 13, predicted against measured gains in Table 14, exact sign tests on the paired blocks, absolute throughput and processor cost, the loopback effect that made a faster client look slower, and the earlier work it builds on. The [section after it](later-changes.tex) on pages 20–21 covers the seven changes switched on since, with Table 15, the paired interval and sign test used, a short model for each change, and shared records, which are implemented and off. The [section on BBR](bbr.tex) on pages 21–23 covers ending TCP at the gateway: proofs of why packet loss caps the usual sender and not BBR, when a split connection pays, the prediction against the measurement in Table 16 and the test matrix in Table 17. Section 23 covers replication and Sections 24–27 provide the [algorithm audit](algorithm-sources.tex). Pages 24–27 cover references, disclosures, the matched comparison and how to interpret the ratios.

FortisWire is part of the [FortisNet Blockchain](https://blockchain.fortisnet.io/) ecosystem. [FortisWire](https://github.com/FortisNet/fortiswire) contains the [C++ implementation](../vpn/). [FortisNet Node OS](https://github.com/FortisNet/node-os) includes the FortisWire driver by default in x86-64 VM builds. The kernel path requires AEGIS-128L. The standalone worker prefers it on eligible peers. [FortisNet VPN](https://github.com/FortisNet/vpn) provides the Flutter clients. See the [protocol guide](../docs/FortisWire.md) and [record profile review](../docs/security/aegis-review.md) for scope and release status.

The [managed gateway update](managed.tex) on page 28 covers DTLS 1.3, the unchanged record budget, the experimental replay window and an isolated library comparison. Tables 18 and 19 separate the connection checks from the measurements. Figure 8 shows all 48 handshake timings. The [raw observations](../docs/benchmarks/native-dtls13/) are also in the offline source archive.

## arXiv preparation

Dawid Planeta is the sole listed author. The repository includes a [submission guide](arxiv/README.md), [upload archive](arxiv/FortisWire-arXiv.tar.gz) and [plain-text metadata](arxiv/metadata.txt). These files are separate from the offline research bundle. The PDF and upload package use the same manuscript. See the closing pages for data availability and AI assistance. Page 26 reports a [native ARM64 three-way comparison](matrix/README.md#native-arm64-three-way-comparison) and a separate [emulated x86-64 client experiment](matrix/README.md#kernel-integration-experiment).

## Verify the source bundle offline

Extract FortisWire-source.tar.gz in an empty directory. The archive includes numerical inputs, the original benchmark summariser, the locally generated figures and a SHA-256 manifest. The included data and summariser are copied from Node under the licence in evidence/LICENSE. Use Python 3.10 or later and a full TeX Live installation.

```sh
python3 -B verify.py
latexmk -pdf -interaction=nonstopmode -halt-on-error FortisWire.tex
```

The manifest detects changes relative to the packaged files. It is unsigned. The checks reproduce the reported exhibits from the archived observations. Fresh hardware measurements require the checkout as described in matrix/README.md. The repository command `sh papers/bundle.sh` assembles the offline archive from the Node tree.

## Reproduce the analysis

Run from the root of the FortisWire checkout with Python 3. The script uses the standard library and the repository's [benchmark report module](../vpn/bench/compare_report.py).

```sh
python3 -B papers/verify.py
```

The [model checks](check_models.py) compare the replay window with a set, packing with dynamic programming and packet loss with exact moments. They test finite examples of the mathematical models independently of the runtime.

The [36-boot dataset](matrix/native.csv) supplies the summary and the FortisWire Kernel comparisons. Percentage changes use unrounded medians. The kernel panels use their own WireGuard controls. No 16-packet or paced kernel trial was recorded.

The analysis script recomputes [summary statistics](../docs/benchmarks/aegis-memory/median.csv) from [42 observations](../docs/benchmarks/aegis-memory/raw.csv), matches the [memory records](../docs/benchmarks/aegis-memory/memory.csv) by workload, implementation and trial, and tests the byte accounting in section 9. It compares the generated tables, plot inputs and CSV SHA-256 digests with the saved LaTeX fragment. Narrative text and conclusions require separate review.

For a fresh run, follow the [experiment instructions](../docs/benchmarks/aegis-memory/README.md) and keep the new output separate from the published data. The measured worker revision was `1ed7eebe60fb`. The paper uses the archive from `3c6df6e3ea6b`. Source links in the paper point to the main branch of [FortisNet Node](https://github.com/FortisNet/node), [FortisNet Node OS](https://github.com/FortisNet/node-os) and [FortisNet VPN](https://github.com/FortisNet/vpn). Fresh experiments require repository access.

## Receive drain data

Tables 11 to 14 are typed from two studies kept outside this directory: the [client loop study](../docs/benchmarks/path-drain/README.md) and the [kernel gateway study](../docs/benchmarks/gateway-drain/README.md). Each holds its raw rows, the run order and the report tool. `python3 -B vpn/bench/path_report.py FILE.csv` recomputes the paired medians and intervals, and `python3 -B vpn/bench/drain_model.py LABEL DIRECTIONS FILE.csv` recomputes the fitted costs, predicted gains, geometric means and sign tests of Tables 13 and 14. Their saved output is in `model.md` beside each study. These tables are not regenerated by `analyse.py`, and `verify.py` does not check them. The same holds for Table 15, which is typed from the [two-guest lab report](../docs/benchmarks/two-guest-lab/README.md): `vpn/bench/lab2_report.py`, `err_queue_report.py` and `agg_report.py` recompute its figures from the raw rows kept there. The [receive drain guide](../docs/receive-drain.md) explains the same material without assuming a networking background.

## Accelerator data

[matrix/accelerator.py](matrix/accelerator.py) recomputes Table 16 and its model columns from the [raw rows](../docs/benchmarks/tcp-accelerator/speed.csv), and `verify.py` fails if the table is stale. `check_models.py` steps the congestion windows and BBR's probing cycle and compares them with the two propositions. Table 17 and the figures in the text are typed from the [accelerator report](../docs/tcp-accelerator.md) and the test output.

## Build the PDF

A full TeX Live or MacTeX installation with latexmk and pdfLaTeX is sufficient. Keep FortisWire.tex, proofs.tex, performance.tex, architecture.tex, experiments.tex, wireguard-studies.tex, algorithm-sources.tex, crossover.tex, receive-drain.tex, later-changes.tex, bbr.tex, managed.tex, source-index.tex, measurements.tex, matrix/tables.tex, matrix/factors.tex, matrix/accelerator.tex, fortispreprint.cls, fortisnet.pdf and fortisshield.pdf together for a standalone build. To deliberately regenerate the exhibits first, run `python3 -B papers/analyse.py` from the repository root and review the diff.

```sh
cd papers
mkdir -p build
latexmk -pdf -interaction=nonstopmode -halt-on-error -outdir=build FortisWire.tex
```

Inspect `build/FortisWire.pdf` before replacing the published copy. The charts are vector drawings generated by TikZ. No downloaded images, shell escape or external bibliography processor are required.

## Typesetting credits

The unchanged [Google DeepMind class](googledeepmind.cls) v0.4 comes from the [Gemini technical report source, v5](https://arxiv.org/src/2312.11805v5) under [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). The [adapted class](fortispreprint.cls) retains that licence and changes the class name, typography, headers and footers. Linux Libertine is paired with the [newtx Libertine math option](https://ctan.org/pkg/newtx). The two-column letter layout draws on the [reference paper](https://arxiv.org/abs/2612.18453). Figures 1–5 each fit a single column. Wider diagrams and tables span both columns. The paper supplies its own header, author and branding. The [FortisNet logo](../docs/assets/fortisnet-logo.svg) was converted to a vector PDF with text outlined using Inkscape. The shield mark on the last page comes from `assets/fortis_mark.svg` in [FortisNet VPN](https://github.com/FortisNet/vpn), converted the same way. FortisNet is responsible for this independent preprint.


## Citation audit

[Quotation ledger](quotation-audit.csv) records the article section, source URL and SHA-256 digest of each verified excerpt. The digest covers only the text between the curly quotation marks, encoded in UTF-8 with whitespace collapsed to a single space. It detects edits since the manual source check. It does not verify a website or establish that an implementation conforms to a specification.

The audit covers algorithms described in the paper, including the native WireGuard comparator, managed gateway options and benchmark analysis. The primary evidence for FortisWire-specific rules is the linked implementation. An external algorithm citation does not establish the safety of the complete composition. The audit excludes transitive library internals and technologies discussed only as possible future work.
