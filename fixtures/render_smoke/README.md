# Render smoke fixtures

1920×1080 PNG grabs rendered by the native painter from the song fixtures in
`fixtures/oracle/*.json` (the same inputs the slide builder tests use):
`<id>_line0.png` is the first line of each oracle song.

Regenerate:

```bash
SEVENTHSLIDE_UPDATE_RENDER_SMOKE=1 ./build/bin/seventhslide_tests_media "[render_smoke]"
```

`tests/test_render_smoke.cpp` re-renders them and compares where
the text is, to within 4 pixels: computers draw a font's edges a little apart.
