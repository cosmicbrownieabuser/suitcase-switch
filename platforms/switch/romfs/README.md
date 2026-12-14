# romfs

Put an `initial_pipeline_cache.db` here to build it into the NRO. At startup, Aurora merges it into the
console's shader cache, and the Preparing shaders screen makes every pipeline in it before the game starts. A
fresh install then shows that screen once, instead of shaders popping in on the title screen and in each new
place.

Any `pipeline_cache.db` from a console's `sdmc:/switch/suitcase/cache/` or a PC's `%APPDATA%\suitcase\` will
do (with the game closed); the more of the game it saw, the more it covers. Only `*.db` files from here go
into the NRO. After adding or changing it, delete `build/switch-release/suitcase.nro` and build: the build
copies it again, and the NRO is made again.
