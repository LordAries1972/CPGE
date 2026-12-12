# Animated loading scene (`LoadingScreen.h`)

Drawn over `Assets/loading.png` while the loader thread is working: pulsing warning light, embers, scan line, chasing lamps, 3D progress bar and corner sparkles.

```cpp
LoadingScreen::Draw(*this, iOrigWidth, iOrigHeight);        // in a backend's 2D pass
LoadingScreen::Draw(*this, iOrigWidth, iOrigHeight, true);  // also draws loading.png first
```

- It does nothing unless `SCENE_GAMETITLE` or `SCENE_GAMEPLAY` is still loading, and every backend already calls it.
- The bar is paced by time (the loader reports no total) and holds at 95% until `bLoaderTaskFinished` is set.
