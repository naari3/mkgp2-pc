# port/nogfx

What the game needs of the console's operating system and disc, on the host:
memory at the console's addresses, threads, time and alarms (`os_min.c`,
`os_thread.c`), files from the disc image (`dvd_min.c`), the ROM font
(`font_min.c`, `os_font_ascii.inc`) and scripted input (`input_script.c`).
Every build of the port uses these.

`gx_min.c` and `video_min.c` are only for the build without graphics
(`port/tools/link_census.py --link`); the one with graphics has `port/gfx`
in their place.
