# Damaged files

What happens when a file is cut short or its bytes are wrong. `tools/robustness/fuzz.cpp` takes real and made-up samples, cuts
them anywhere or changes up to twelve places (random bytes, limits, sizes, not-a-number values, mostly in the first 4 KiB where
the tables are) and does with each what the program does: opens it, draws it, writes its description and file check, plays its
first motion, draws again; for a third of them it also makes the copy for Blender and opens up to 40 files inside.

The core is built with the address and undefined-behaviour checkers, which stop at the first read or write outside a buffer,
overflow of a signed number or similar.

| Date | Samples | Damaged files | Found |
| --- | --- | --- | --- |
| 2026-12-30 | 154 | about 17 000 | three faults, all mended the same day |

1. An item table with a place 10^36 away made the grid of the plan draw without end until memory was full. The grid now ends
   whatever the numbers (`light_scene_test`).
2. A motion with an endless value overflowed a number while its chart was drawn.
3. The same in the picture of an effect. All drawings now turn numbers into pixels in one place that takes any (`raster::whole`).

After the last of them, seven runs with 8 243 damaged files found nothing more.

It does not show that a damaged file is *described* correctly, only that it does no harm. The samples come from the owner's copy
of the game and are not in this repository.

```sh
cmake -S app/src/main/cpp -B asan -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-sanitize=float-divide-by-zero -O1 -g1"
cmake --build asan --target dmc_reader_capi
g++ -std=c++23 -O1 -g1 -fsanitize=address,undefined -Iapp/src/main/cpp/capi/include tools/robustness/fuzz.cpp \
  -o fuzz -Wl,--start-group asan/*.a -Wl,--end-group -lpthread -ldl
ASAN_OPTIONS=detect_leaks=0 ./fuzz 600 1 6000000 samples/*
```
