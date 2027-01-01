# Live Earth

A 74-second interactive adaptation of the Hilbert edit. Requires Apple silicon, clang++, Python 3, ffmpeg, Node with the reel dependencies installed, and a WebGPU browser. From this directory, prepare the ignored local media once, then start the loopback server.

```sh
sh prepare.sh /absolute/path/to/reel/opus2/assets
python3 serve.py
```

Open http://127.0.0.1:4187. Play, pause or scrub. Space toggles playback and the arrow keys seek five seconds when focus is outside the controls. Explore lets you drag, pinch or scroll, and click a new search origin. My area requests browser location only when selected. The page rounds it to tenths of a degree before querying localhost. A map request can disclose the approximate view area to imagery providers.

Open http://127.0.0.1:4187/scenes.html for the chapter-based version. Interacting during playback pauses the lesson. Drag or scroll to scrub within that chapter. Playback resumes after 4.5 seconds without activity. Selecting a chapter, explicitly pausing, or choosing Stay paused waits for Resume. Point at a Hilbert turn to inspect its one-based cell and parent. Tap the map at Search origin or in Box tree to rerun the query. Resuming returns to the selected city.

## How it works

- The continuous film follows the Hilbert audio mix. Scenes loops the music-only edit independently, so studying, seeking and resuming leave the music uninterrupted. Mute silences it. The visual timeline holds at the chosen example while lesson-specific highlights loop, unless reduced motion is enabled. No video frames are loaded. The camera, transitions and explanatory graphics are adapted for live playback.
- WebGPU shades the globe. A transparent canvas projects the original cube-face Hilbert traversal and the live search data. The wide shot samples 25,000 of the million simulated places.
- The local process builds earth::Places from the original seeded distribution. Every request compares both the tree and the atlas-enabled search against an exhaustive scan. The compiler flag for private access exposes the atlas record for visualization without changing the library.
- The tree scene draws illustrative screen bounds around the actual visited leaf groups. These rectangles are not the internal 3D pruning bounds. The atlas diagram shows record slots, including padding. Its four-slot highlight illustrates SIMD grouping. Queries with no record show the tree fallback.
- The wide view uses a 4K day texture and 8K lights. During descent, a local 3×3 tile window samples the 16K NASA original. EOX 2016 WMS imagery at two scales covers regional and city views. Run python3 cache.py from this directory to warm missing preset images. The four preset cities can use these files offline. Panning requests new imagery after a short delay. Above 83° latitude only the globe fallback is available.
- Central Tokyo and New York add a feathered 6×6 aerial mosaic at zoom 15 from [GSI Japan](https://maps.gsi.go.jp/development/ichiran.html) and [NYC Orthos 2022](https://tiles.arcgis.com/tiles/yG5s3afENB5iO9fj/arcgis/rest/services/NYC_Orthos_2022/MapServer). The online layers use public endpoints without API keys. Unavailable layers fall back to the underlying imagery. The current renderer uses JavaScript and WGSL with a native C++ service. It does not require Blood.

Day and night imagery from NASA Blue Marble and Black Marble. Regional and city imagery uses [EOxCloudless](https://cloudless.eox.at) by EOX IT Services GmbH, modified Copernicus Sentinel data 2016, graded for the scene, [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/).
