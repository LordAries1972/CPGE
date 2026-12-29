# VectorGallery

Viewer for the engine's shared `VectorShapes` model library (singles, primitives, fleet, morph add-ons).

```cpp
#include "VectorGallery.h"

static VectorGallery gallery;                 // one instance; models are built on the first Render

// each frame, in the 2D pass (render thread):
gallery.Render(*renderer, float(renderer->iOrigWidth), float(renderer->iOrigHeight), deltaSeconds);

// on input:
gallery.Next();   // or gallery.Prev();
```
