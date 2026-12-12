// LoadingScreen.h -- the animated loading scene drawn over Assets/loading.png while the loader thread is working.
#pragma once

class Renderer;

namespace LoadingScreen
{
    // Call from each backend's 2D pass.  Does nothing unless SCENE_GAMETITLE / SCENE_GAMEPLAY is still loading.
    // drawImage: also draw loading.png first, for backends whose frame has not already done so.
    void Draw(Renderer& r, int width, int height, bool drawImage = false);
}
