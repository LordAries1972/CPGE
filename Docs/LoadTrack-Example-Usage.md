# LoadTrack - Example Usage

`LoadTrack.h` is a small, thread-safe registry of what the engine is bringing into memory, used by the loading screen.

## Reporting work

A loader calls `Note` when it **starts** a file (any thread):

```cpp
LoadTrack::Note(LoadTrack::kModel, filename);
LoadTrack::Note(LoadTrack::kDecrypt, std::wstring());   // stage only, no name kept
```

| Kind | Noted by | Stage text |
|---|---|---|
| `kDecrypt` | `AssetCache` load, encrypted entries | DECRYPTING DATA |
| `kCache` | `AssetCache` load | RETRIEVING CACHED DATA |
| `kModel` | `Model` loaders | LOADING 3D MODELS |
| `kScene` | `SceneManager` loaders | LOADING SCENES |
| `kTexture3D` | renderer texture loads | LOADING TEXTURES |
| `kImage2D` | renderer 2D loads | LOADING GRAPHICS |
| `kMusic` | music start | LOADING MUSIC |

## Showing the stage

```cpp
const wchar_t* stage = LoadTrack::StageLabel(L"LOADING SOUND EFFECTS");
```

`StageLabel` returns the text for the first busy kind (table order), or the `idle` text you pass when none is busy.
A kind is busy for 400 ms after its latest `Note` (`Active(kind, ms)`).

* It never returns a file name or a count, so the screen reveals nothing about the program's contents.
* It only changes while the loading screen is redrawing: work that blocks the render thread shows after it finishes, if at all.
* The arcade loading screen draws the stage under the percentage; while it builds its meshes it shows LOADING VECTOR MODELS.

## Adding a new kind

Add it to `Kind` before `kKindCount`, add its row to the table in `StageLabel`, and call `Note` from the loader.

## Related: health warning screen

The warning shown before loading (`HwStep` / `HwPulse` in `main-gaming-funcs.cpp`) swells the headline, warning
triangles and STOP sign and breathes glows once a second. Keep it smooth and slow with no full-screen flash, as the
screen warns about flashing lights. The swelling parts use `Renderer::DrawTextureQuad` on the same picture, with
rectangles given in pixels of the 1672 x 941 image: update them if the picture changes.
