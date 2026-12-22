#pragma once

namespace cf {
namespace config {
namespace game {

bool IsResettiDisabled();
bool SkipSplashScreens();
float GetGrassDeteriorationScale();
float GetGrassRestorationScale();
// game.debug.balloonTest: a present balloon at every minute in town (src/d_a_balloonNP/d_a_balloon.cpp)
bool BalloonTest();
// Logs that a present balloon was sent
void NoteBalloonSent(bool test);

}
}
}
