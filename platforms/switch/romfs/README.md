# romfs

`initial_pipeline_cache.db` here is built into the NRO. At startup, Aurora merges it into the console's
shader cache, and the Preparing shaders screen makes every pipeline in it before the game starts. A fresh
install then shows that screen once, instead of shaders popping in on the title screen and in each new
place.

The list in the repository was recorded on a Switch over several play sessions (the town, houses, shops and the city): 739 pipelines. Each row is a pipeline's recipe (Aurora's GX render state: blending, texture stages,
vertex layout) under a hash; it holds no game data, and the recipes are the same on every platform.

To extend it, any `pipeline_cache.db` from a console's `sdmc:/switch/suitcase/cache/` or a PC's
`%APPDATA%\suitcase\` will do (with the game closed); the more of the game it saw, the more it covers. To
merge rather than replace, put this list next to the saves as `initial_pipeline_cache.db`, run the game once,
and copy the console's `cache/pipeline_cache.db` back here. Only `*.db` files from here go into the NRO.
After changing it, delete `build/switch-release/suitcase.nro` and build: the build copies it again, and the
NRO is made again.
