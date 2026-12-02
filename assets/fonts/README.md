# Embedded host font

The SDL host interface uses Atkinson Hyperlegible Regular and Bold from the Google Fonts distribution. The checked-in [raster atlas](../../src/platform/host_font.inc) contains printable ASCII glyphs rasterized at 13 px and 20 px for 1× output and at 26 px and 40 px for 2× output, with four coverage levels. BeBox does not need a system font or font library to render the interface.

The original font is distributed under the [SIL Open Font License 1.1](Atkinson-Hyperlegible-OFL.txt). Its upstream source is the `ofl/atkinsonhyperlegible` directory of the Google Fonts repository.
