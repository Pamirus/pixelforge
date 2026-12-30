# pixelforge

[![CI](https://github.com/Pamirus/pixelforge/actions/workflows/ci.yml/badge.svg)](https://github.com/Pamirus/pixelforge/actions/workflows/ci.yml)

A command-line program that applies filters to photos, and a lab for measuring what modern C++ techniques really cost.

It starts as plain C with `malloc` and `free` and moves to C++20 stage by stage: RAII, move semantics, views, templates, concepts, data layout, threads and lazy evaluation. Every stage has a git tag (`v0` to `v12`) and is timed on the same 4K photo, so any two can be compared.

| Original | `--grayscale` | `--brightness 60` |
|---|---|---|
| ![Original photo](docs/images/cat.jpg) | ![Grayscale](docs/images/cat-grayscale.jpg) | ![Brightness +60](docs/images/cat-brightness-60.jpg) |

| `--negative` | `--threshold 110` | `--blur 3` |
|---|---|---|
| ![Negative](docs/images/cat-negative.jpg) | ![Threshold at 110](docs/images/cat-threshold-110.jpg) | ![Box blur, radius 3](docs/images/cat-blur-3.jpg) |

Photo: "Young tabby cat keeping watch" by W.carter, CC0 ([details](images/README.md)).

## Usage

Filters run in the order given:

```sh
build/src/pixelforge images/cat-4k.jpg out.jpg --grayscale --brightness 20
```

| Option | Effect |
|---|---|
| `--grayscale` | Replaces R, G and B with their average |
| `--brightness N` | Adds N (−255 to 255) to every channel |
| `--negative` | Replaces every channel value v with 255 − v |
| `--threshold N` | Makes pixels with a gray level of at least N (0 to 255) white, the rest black |
| `--flip-horizontal` | Mirrors the image left to right |
| `--flip-vertical` | Mirrors the image top to bottom |
| `--rotate` | Turns the image 90° clockwise; repeat it for 180° or 270° |
| `--blur N` | Box blur: replaces each pixel with the average of the pixels up to N (1 to 10) away, a (2N+1) × (2N+1) square |
| `--sharpen` | Makes edges crisper: five times each pixel minus its four neighbours |
| `--sobel` | Edge detection: bright where the gray level changes fast, black in flat areas |
| `--time` | Prints how long loading, each filter and saving take |

The output format follows the extension: `.png`, `.jpg` or `.bmp`. The C baseline, `build/baseline_c/pixelforge_c`, takes the same arguments but has only grayscale and brightness.

## Building

Needs CMake 3.25 or newer and a C++20 compiler.

```sh
cmake -B build        # Release unless CMAKE_BUILD_TYPE says otherwise
cmake --build build
ctest --test-dir build --output-on-failure
```

The first configure downloads GoogleTest and Google Benchmark. Pass `-DPIXELFORGE_BUILD_TESTS=OFF` or `-DPIXELFORGE_BUILD_BENCHMARKS=OFF` to skip them.

## Results

Time for one filter on a 3840 × 2160 photo (Apple A18 Pro, Apple Clang 21, Release build). The stages up to `v11` compare techniques; `v12` made the program itself faster:

| Filter | What changed | `v11` | `v12` | Faster |
|---|---|---|---|---|
| Grayscale | The loop counts pixels, so Clang can vectorize it | 4.54 ms | 1.10 ms | 4.1 times |
| Brightness | Saturating 8-bit arithmetic instead of 32-bit | 1.84 ms | 0.410 ms | 4.5 times |
| Horizontal flip | NEON instructions that reverse 16 pixels at a time (on ARM) | 4.15 ms | 0.485 ms | 8.6 times |
| Vertical flip | Rows are swapped in 64-byte pieces | 4.52 ms | 0.455 ms | 9.9 times |
| Rotation | Works in blocks of 16 × 16 pixels | 11.5 ms | 4.75 ms | 2.4 times |
| Box blur, radius 2 | Running sums instead of adding up the whole window for every pixel | 169 ms | 21.6 ms | 7.8 times |

Each time is the middle of three rounds of 30 runs on `images/cat-4k.jpg`.

- [docs/summary.md](docs/summary.md): what every stage showed, on one page
- [docs/measurements.md](docs/measurements.md): every table, how it was measured and what explains it
- [docs/ROADMAP.md](docs/ROADMAP.md): the plan, stage by stage

## Third-party code

| Library | Used for | License |
|---|---|---|
| [stb_image, stb_image_write](https://github.com/nothings/stb) | Reading and writing PNG and JPEG, vendored in `third_party/stb` | MIT or public domain |
| [GoogleTest](https://github.com/google/googletest) 1.18.0 | Unit tests, downloaded at configure time | BSD 3-Clause |
| [Google Benchmark](https://github.com/google/benchmark) 1.10.0 | Microbenchmarks, downloaded at configure time | Apache 2.0 |

## License

MIT. See [LICENSE](LICENSE).
