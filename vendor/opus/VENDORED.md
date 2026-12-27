# Vendored libopus

The part of libopus that RubraSpice needs (BSD-3-Clause, `COPYING`). Do not edit files here.

- Version: 1.6.1 (2026-01-14), taken 2026-12-27 from `https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz`, SHA256 `6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1` (as on opus-codec.org).
- Files: the 128 C files that one encoder and one decoder link in the float build, the 56 headers these include, `COPYING`, `AUTHORS`. Left out: multistream and projection, the fixed-point build, `dnn/` (deep PLC, DRED, OSCE), assembly and SIMD, tests, build systems.
- Build: `nob.c` (`opus_flags`), its own archive `libopus.a`, only `src/core/rs_opus.c` includes `opus.h`.
- Update: unpack the new release, check its SHA256, link a program with `opus_encode` and `opus_decode` against all float sources with a linker map, copy the C files the map names and the headers `-MMD` lists. Then T071 and T072. Follow the security notes of upstream releases: the decoder reads what a server sends.
