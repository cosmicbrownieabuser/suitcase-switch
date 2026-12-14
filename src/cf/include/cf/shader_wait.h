// Waiting for a new scene's shaders behind the scene change's black screen (src/cf/game/shader_wait.cpp).
#pragma once

namespace cf {
namespace shaders {

// Asked by dScene_c::preExecute each frame before it starts a scene's fade-in, while the screen is black:
// true keeps it black (and the new scene running behind it) for another frame.
bool HoldFadeIn();

} // namespace shaders
} // namespace cf
