# Preparing local Doom data for Jade

The Jade source intentionally contains no IWAD.  If you have a valid Doom 1
IWAD you are entitled to use, make a local Jade asset from it:

```sh
cc -std=c17 -Wall -Wextra -Werror tools/doom/strip_wad.c -o /tmp/jade-strip-wad
/tmp/jade-strip-wad /path/to/DOOM1.WAD main/doom/doom1_jade.wad
./tools/switch_to.sh jade_v2 --dev --jtag --doom
```

The generated WAD keeps the resources needed for E1M1: required patches,
sprites, flats, and the E1M1 map block. It removes music, sound effects,
demos, and all other maps. It is ignored by git. Run `idf.py build` after it
exists: CMake embeds it into the optional Doom firmware image, where it is
available to the engine as `doom1.wad` without a filesystem.

The script prints the exact WAD size. The complete Jade Plus firmware must
remain below its 4,024 KiB OTA application partition. With the reference Doom
1 WAD used during development, this produces a 1.98 MiB asset and a 3.58 MiB
firmware image. Treat those measurements as a guide, not a compatibility
guarantee for a different input IWAD. Never commit or redistribute the
generated file unless you have the rights to do so.

## Reproducibility check

The generator is deterministic: with byte-identical input, a supported C
compiler produces a byte-identical Jade WAD. After generating the local asset,
record or compare both hashes:

```sh
shasum -a 256 /path/to/DOOM1.WAD main/doom/doom1_jade.wad
```

For the development reference IWAD, the input hash was
`1d7d43be501e67d927e415e0b8f3e29c3bf33075e859721816f652a526cac771` and the
generated asset was 2,081,038 bytes with SHA-256
`17df78f1cf33b007d61d188e58843088df5f5ab50eb3a92a8e2b6c03ae86f23c`.

These hashes document the build without distributing the proprietary Doom
resources. A differently versioned or locally modified IWAD is expected to
produce a different output hash and should be rebuilt and size-checked before
flashing.
