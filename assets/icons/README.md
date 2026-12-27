# Carbon icons

The SVG files in `carbon/` are the original 32-pixel icons from
`@carbon/icons` version 11.94.0. They are copyright IBM Corp. and licensed
under Apache-2.0; see `../licenses/Carbon-Apache-2.0.txt` and
`../licenses/NOTICE.txt`.

The system reads `../fonts/CarbonIcons.ttf` from disk at runtime. It is a
derived font generated from these SVGs, with private-use code points assigned
by `tools/build_carbon_font.py`. To rebuild the font and its C code-point
definitions, install Python FontTools and run from the repository root:

```sh
python3 tools/build_carbon_font.py
```

The generated font is checked in, so normal builds do not require FontTools.
