#pragma once
// ====================================================================================================================================
//  VectorGallery - the engine's model library viewer: every shared VectorShapes model, one at a time, turning under a camera.
//  Usage (see Docs/VectorGallery-Example-Usage.md): keep one instance, call Render() once per frame from your 2D pass, Next()/Prev() on input.
//  COST: meshes are built once on the first Render (or Build()); afterwards a frame allocates nothing.  Render thread only.
// ====================================================================================================================================
#include "VectorRender.h"
#include "VectorShapes.h"
#include <string>
#include <vector>

class Renderer;

class VectorGallery
{
public:
    void Build();                                        // builds every model (safe to call again; does the work once)
    void Next() { Step(1); }
    void Prev() { Step(-1); }
    int  Count() const { return static_cast<int>(m_items.size()); }
    int  Current() const { return m_current; }
    // Draws the current model centred in a w x h client area, with its name and number.  dt = seconds since the last frame.
    void Render(Renderer& r, float w, float h, float dt);

private:
    struct Item { std::wstring name; MyShapes::Mesh mesh; };
    void Add(const wchar_t* name, MyShapes::Mesh mesh);
    void Step(int by);

    std::vector<Item> m_items;
    MyVR::MyVectorRender m_vr;
    int   m_current = 0;
    float m_time = 0.0f;
    std::wstring m_caption;                              // "NAME  3 / 100", rebuilt only when the model changes
};
