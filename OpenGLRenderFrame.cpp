// ---------------------------------------------------------------------------------------------------------------
// OpenGLRenderFrame.cpp  —  OpenGL Render Loop & Scene Rendering
// ---------------------------------------------------------------------------------------------------------------
// Implements OpenGLRenderer::RenderFrame() and the scene-specific rendering helpers
// RenderGamePlay() and RenderIntroMovie().
//
// Pipeline order (mirrors DXRenderFrame.cpp / VULKAN_RenderFrame.cpp):
//   1) Safety guards, acquire exclusive lock
//   2) Clear colour + depth buffers, calculate delta time
//   3) Update camera animation
//   4) Scene-specific 3D rendering (RenderGamePlay / RenderIntroMovie)
//   5) 2D overlay composite (FX scrollers, particles, text scrollers)
//   6) FX rendering (fades, starfield, tunnel)
//   7) GUI rendering
//   8) SwapBuffers (present)
// ---------------------------------------------------------------------------------------------------------------
/* ----------------------------------------------------------------
   DO NOT INCLUDE THIS FILE!!! THE PROJECT ITSELF SCOPES THIS FILE!
/* ---------------------------------------------------------------- */
#include "Includes.h"
#include "LoadingScreen.h"
#include "CriticalAlert.h"
#include "SystemInfo.h"
#include "KeyboardHandler.h"
#include "FramePacer.h"

#if defined(__USE_OPENGL__)

#include <set>                                                                  // GLStageCheck de-duplication
#include <utility>

#include "OpenGLRenderer.h"
#include "BuildInfo.h"
#include "Debug.h"
#include "ExceptionHandler.h"
#include "WinSystem.h"
#include "Configuration.h"
#include "FXManager.h"
#include "GUIManager.h"
#include "ConsoleWindow.h"
#include "Models.h"
#include "Lights.h"
#include "SceneManager.h"
#include "ShaderManager.h"
#include "MoviePlayer.h"
#include "ScreenRecorder.h"
#include "RecordingGate.h"
#include "ThreadManager.h"

extern HWND                  hwnd;
extern HINSTANCE             hInst;
extern GUIManager            guiManager;
extern ConsoleWindow         consoleWindow;
extern Debug                 debug;
extern ExceptionHandler      exceptionHandler;
extern SystemUtils           sysUtils;
extern SceneManager          scene;
extern ThreadManager         threadManager;
extern FXManager           fxManager;
extern Vector2               myMouseCoords;
extern Model                 models[MAX_MODELS];
extern LightsManager         lightsManager;
extern MoviePlayer           moviePlayer;
extern WindowMetrics         winMetrics;
extern ScreenRecorder        screenRecorder;
extern Configuration         config;
extern std::atomic<bool>     bResizeInProgress;
extern std::atomic<bool>     bFullScreenTransition;
extern bool                  bResizing;

#ifdef __USE_SCRIPT_MANAGER__
#include "ScriptManager.h"
extern ScriptManager scriptManager;
#endif

#pragma warning(push)
#pragma warning(disable: 4101)

// ---------------------------------------------------------------------------------------------------------------
// 3D scene rendering helper
// ---------------------------------------------------------------------------------------------------------------
// Upload per-draw shader data for a single model primitive.
//
// Two shader paths share this function:
//   UBO path (ModelVertex/ModelPixel.glsl) — matrices/lights/material come from UBOs
//     already uploaded by RenderGamePlay(); only texture bindings are needed here.
//     All individual-uniform locations (u.uModel, u.uView, …) are -1 for this path,
//     so every glUniform* call below is guarded by ">= 0" and becomes a no-op.
//
//   Embedded fallback (k_3dVertGLSL / k_3dFragGLSL) — uses individual uniforms, no UBOs.
//     LoadShaders() populates the m_uniforms3D locations when the embedded shaders are
//     active, so the guarded uploads below fire and provide matrices/lights/material.
static void UploadModelUniformsCached(
    const OpenGLRenderer::CachedUniforms3D& u,
    const glm::mat4& view, const glm::mat4& proj,
    const glm::vec3& camPos, const Matrix4x4& worldMat4,
    const std::vector<LightStruct>& allLights, int lightCount,
    const ModelInfo& mi)
{
    // ── Individual matrix/camera uniforms (embedded fallback only) ────────────────
    // For the embedded k_3dVertGLSL shader: worldMat4 is DX row-major; uploading
    // with GL_FALSE causes OpenGL to interpret it column-major, which effectively
    // transposes it — matching the OpenGL column-major convention for the same transform.
    // view and proj are GLM column-major and are uploaded directly (no transpose).
    if (u.uModel      >= 0) glUniformMatrix4fv(u.uModel,      1, GL_FALSE, &worldMat4.m[0][0]);
    if (u.uView       >= 0) glUniformMatrix4fv(u.uView,       1, GL_FALSE, glm::value_ptr(view));
    if (u.uProjection >= 0) glUniformMatrix4fv(u.uProjection, 1, GL_FALSE, glm::value_ptr(proj));
    if (u.uViewPos    >= 0) glUniform3f(u.uViewPos, camPos.x, camPos.y, camPos.z);
    if (u.uAlpha      >= 0) glUniform1f(u.uAlpha, 1.0f);

    // ── Lights (embedded fallback only) ─────────────────────────────────────────
    if (u.uLightCount >= 0) glUniform1i(u.uLightCount, lightCount < 8 ? lightCount : 8);   // fallback shader: uLights[8]
    for (int i = 0; i < lightCount && i < 8; ++i) {
        const auto& ll = u.lights[i];
        const auto& ls = allLights[i];
        if (ll.position  >= 0) glUniform3f(ll.position,  ls.position.x,  ls.position.y,  ls.position.z);
        if (ll.direction >= 0) glUniform3f(ll.direction, ls.direction.x, ls.direction.y, ls.direction.z);
        if (ll.color     >= 0) glUniform3f(ll.color,     ls.color.x,     ls.color.y,     ls.color.z);
        if (ll.ambient   >= 0) glUniform3f(ll.ambient,   ls.ambient.x,   ls.ambient.y,   ls.ambient.z);
        if (ll.intensity >= 0) glUniform1f(ll.intensity, ls.intensity);
        if (ll.range     >= 0) glUniform1f(ll.range,     ls.range);
        if (ll.innerCone >= 0) glUniform1f(ll.innerCone, ls.innerCone);
        if (ll.outerCone >= 0) glUniform1f(ll.outerCone, ls.outerCone);
        if (ll.type      >= 0) glUniform1i(ll.type,      ls.type);
        if (ll.active    >= 0) glUniform1i(ll.active,    ls.active);
    }
    // Legacy single-light fallback uniforms in k_3dFragGLSL
    if (u.uLightDir   >= 0) {
        glm::vec3 dir = (lightCount > 0) ? glm::vec3(allLights[0].direction.x, allLights[0].direction.y, allLights[0].direction.z) : glm::vec3(0,-1,0);
        glUniform3f(u.uLightDir,   dir.x, dir.y, dir.z);
    }
    if (u.uLightColor >= 0) {
        glm::vec3 col = (lightCount > 0) ? glm::vec3(allLights[0].color.x, allLights[0].color.y, allLights[0].color.z) : glm::vec3(1,1,1);
        glUniform3f(u.uLightColor, col.x, col.y, col.z);
    }
    if (u.uAmbient    >= 0) {
        glm::vec3 amb = (lightCount > 0) ? glm::vec3(allLights[0].ambient.x, allLights[0].ambient.y, allLights[0].ambient.z) : glm::vec3(0.2f,0.2f,0.2f);
        glUniform3f(u.uAmbient, amb.x, amb.y, amb.z);
    }

    // ── Material uniforms (embedded fallback only) ────────────────────────────
    bool hasDiffuse  = !mi.textureIDs.empty()    && mi.textureIDs[0]    != 0;
    bool hasNormal   = !mi.normalMapIDs.empty()  && mi.normalMapIDs[0]  != 0;
    bool hasMetallic = mi.useMetallicMap         && mi.metallicTexID    != 0;
    bool hasRoughness= mi.useRoughnessMap        && mi.roughnessTexID   != 0;
    bool hasAO       = mi.useAOMap               && mi.aoTexID          != 0;
    bool hasEnv      = mi.useEnvironmentMap      && mi.envTexID         != 0;
    bool hasGloss    = mi.useGlossMap            && mi.glossTexID       != 0;
    bool hasEmissive = mi.useEmissiveMap         && mi.emissiveTexID    != 0;

    if (u.uHasDiffuse    >= 0) glUniform1i(u.uHasDiffuse,    hasDiffuse  ? 1 : 0);
    if (u.uHasNormalMap  >= 0) glUniform1i(u.uHasNormalMap,  hasNormal   ? 1 : 0);
    if (u.uHasGlossMap   >= 0) glUniform1i(u.uHasGlossMap,   hasGloss    ? 1 : 0);
    if (u.uHasEmissiveMap>= 0) glUniform1i(u.uHasEmissiveMap,hasEmissive ? 1 : 0);
    if (u.uNormalScale   >= 0) glUniform1f(u.uNormalScale,   hasNormal   ? 1.0f : 0.0f);
    if (u.uMetallic      >= 0) glUniform1f(u.uMetallic,      mi.metallic);
    if (u.uRoughness     >= 0) glUniform1f(u.uRoughness,     mi.roughness);
    if (u.uKd            >= 0) glUniform3f(u.uKd,            1.0f, 1.0f, 1.0f);
    if (u.uKa            >= 0) glUniform3f(u.uKa,            0.35f, 0.35f, 0.35f);
    if (u.uKs            >= 0) glUniform3f(u.uKs,            0.5f, 0.5f, 0.5f);
    if (u.uNs            >= 0) glUniform1f(u.uNs,            32.0f);
    if (u.uEmissiveFactor>= 0) glUniform3f(u.uEmissiveFactor,0.0f, 0.0f, 0.0f);
    if (u.uEmissiveStr   >= 0) glUniform1f(u.uEmissiveStr,   1.0f);

    // ── Scene reflections (embedded fallback shader only) ────────────────────
    // Zero scales switch the effects off; the probe / planar textures are per-frame state on units 10 / 11.
    if (u.uReflParams >= 0)
        glUniform3f(u.uReflParams, g_reflectionFrame.active ? g_reflectionFrame.scale : 0.0f,
                    g_reflectionFrame.maxMip, g_reflectionFrame.blur);
    const bool planarOn = g_planarFrame.active && mi.planarPlaneIndex >= 0 && (mi.planarReflector || mi.planarTagState == 1);
    if (u.uPlanarStrength >= 0) glUniform1f(u.uPlanarStrength, planarOn ? std::clamp(mi.planarStrength, 0.0f, 1.0f) : 0.0f);
    if (u.uPlanarIndex    >= 0) glUniform1f(u.uPlanarIndex,    planarOn ? static_cast<float>(mi.planarPlaneIndex) : 0.0f);
    if (u.uPlanarParams   >= 0)
        glUniform4f(u.uPlanarParams,
                    g_planarFrame.active ? static_cast<float>(std::clamp(config.myConfig.planarStrength, 0.0L, 1.0L)) : 0.0f,
                    static_cast<float>(std::clamp(config.myConfig.planarDistortion, 0.0L, 1.0L)),
                    1.0f / std::max(g_planarFrame.screenW, 1.0f), 1.0f / std::max(g_planarFrame.screenH, 1.0f));
    if (u.uPlanarPlanes   >= 0)
    {
        float pl[16] = {};
        for (int p = 0; p < MAX_PLANAR_PLANES; ++p)
        {
            const bool used = p < g_planarFrame.planeCount;
            pl[p * 4 + 0] = used ? g_planarFrame.planes[p].n[0] : 0.0f;
            pl[p * 4 + 1] = used ? g_planarFrame.planes[p].n[1] : 1.0f;
            pl[p * 4 + 2] = used ? g_planarFrame.planes[p].n[2] : 0.0f;
            pl[p * 4 + 3] = used ? g_planarFrame.planes[p].d    : 0.0f;
        }
        glUniform4fv(u.uPlanarPlanes, MAX_PLANAR_PLANES, pl);
    }

    // ── Texture bindings (both paths) ────────────────────────────────────────
    // Bind each map to its fixed texture unit.  Sampler uniforms were set once in
    // LoadShaders() so only the GL_TEXTURE* state needs to change per draw call.
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,      hasDiffuse  ? mi.textureIDs[0]  : 0);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,      hasNormal   ? mi.normalMapIDs[0]: 0);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D,      hasMetallic ? mi.metallicTexID  : 0);
    glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D,      hasRoughness? mi.roughnessTexID : 0);
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D,      hasAO       ? mi.aoTexID        : 0);
    glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_CUBE_MAP,hasEnv      ? mi.envTexID       : 0);
    glActiveTexture(GL_TEXTURE6); glBindTexture(GL_TEXTURE_2D,      hasGloss    ? mi.glossTexID    : 0);
    glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D,      hasEmissive ? mi.emissiveTexID : 0);
    // t8/t9 shadow maps are per-frame state bound by RenderShadowPassGL() - not touched here.
    glActiveTexture(GL_TEXTURE0); // Leave unit 0 active (conventional default)
}

// Fallback path for custom per-model shaders: sets sampler uniforms by name then binds textures.
// UBOs (ConstantBuffer binding 0, MaterialBuffer binding 4, GlobalLightBuffer binding 3) are
// already uploaded in RenderGamePlay() and remain bound globally, so custom shaders that use
// the same layout(std140, binding=N) declarations will receive the correct data automatically.
static void UploadModelUniformsDynamic(GLuint prog,
    const glm::mat4& /*view*/, const glm::mat4& /*proj*/,
    const glm::vec3& /*camPos*/, const Matrix4x4& /*worldMat4*/,
    const std::vector<LightStruct>& /*allLights*/, int /*lightCount*/,
    const ModelInfo& mi)
{
    auto loc = [prog](const char* n) { return glGetUniformLocation(prog, n); };

    // Set sampler uniforms to their fixed texture units.
    GLint lD = loc("diffuseTexture"), lN = loc("normalMap"),   lMe = loc("metallicMap");
    GLint lR = loc("roughnessMap"),   lA = loc("aoMap"),        lE  = loc("environmentMap");
    GLint lG = loc("glossMap"),       lEM = loc("emissiveMap"), lS  = loc("shadowMap");
    if (lD  >= 0) glUniform1i(lD,  TEXTURE_UNIT_DIFFUSE);
    if (lN  >= 0) glUniform1i(lN,  TEXTURE_UNIT_NORMAL);
    if (lMe >= 0) glUniform1i(lMe, TEXTURE_UNIT_METALLIC);
    if (lR  >= 0) glUniform1i(lR,  TEXTURE_UNIT_ROUGHNESS);
    if (lA  >= 0) glUniform1i(lA,  TEXTURE_UNIT_AO);
    if (lE  >= 0) glUniform1i(lE,  TEXTURE_UNIT_ENVIRONMENT);
    if (lG  >= 0) glUniform1i(lG,  TEXTURE_UNIT_GLOSS);
    if (lEM >= 0) glUniform1i(lEM, TEXTURE_UNIT_EMISSIVE);
    if (lS  >= 0) glUniform1i(lS,  TEXTURE_UNIT_SHADOW);
    GLint lLS = loc("localShadowMaps");
    if (lLS >= 0) glUniform1i(lLS, TEXTURE_UNIT_LOCAL_SHADOW);
    GLint lSP = loc("sceneProbe");
    if (lSP >= 0) glUniform1i(lSP, TEXTURE_UNIT_SCENE_PROBE);
    GLint lPL = loc("planarMap");
    if (lPL >= 0) glUniform1i(lPL, TEXTURE_UNIT_PLANAR);

    // Bind model textures to the matching units.
    bool hasDiffuse  = !mi.textureIDs.empty()    && mi.textureIDs[0]    != 0;
    bool hasNormal   = !mi.normalMapIDs.empty()  && mi.normalMapIDs[0]  != 0;
    bool hasMetallic = mi.useMetallicMap         && mi.metallicTexID    != 0;
    bool hasRoughness= mi.useRoughnessMap        && mi.roughnessTexID   != 0;
    bool hasAO       = mi.useAOMap               && mi.aoTexID          != 0;
    bool hasEnv      = mi.useEnvironmentMap      && mi.envTexID         != 0;
    bool hasGloss    = mi.useGlossMap            && mi.glossTexID       != 0;
    bool hasEmissive = mi.useEmissiveMap         && mi.emissiveTexID    != 0;
    glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D,      hasDiffuse  ? mi.textureIDs[0]  : 0);
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D,      hasNormal   ? mi.normalMapIDs[0]: 0);
    glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D,      hasMetallic ? mi.metallicTexID  : 0);
    glActiveTexture(GL_TEXTURE3); glBindTexture(GL_TEXTURE_2D,      hasRoughness? mi.roughnessTexID : 0);
    glActiveTexture(GL_TEXTURE4); glBindTexture(GL_TEXTURE_2D,      hasAO       ? mi.aoTexID        : 0);
    glActiveTexture(GL_TEXTURE5); glBindTexture(GL_TEXTURE_CUBE_MAP,hasEnv      ? mi.envTexID       : 0);
    glActiveTexture(GL_TEXTURE6); glBindTexture(GL_TEXTURE_2D,      hasGloss      ? mi.glossTexID    : 0);
    glActiveTexture(GL_TEXTURE7); glBindTexture(GL_TEXTURE_2D,      hasEmissive   ? mi.emissiveTexID : 0);
    // t8/t9 shadow maps are per-frame state bound by RenderShadowPassGL() - not touched here.
    glActiveTexture(GL_TEXTURE0);
}

// ---------------------------------------------------------------------------------------------------------------
// Render-pipeline diagnostics (render thread only).
//   GLStageCheck    - drains glGetError after a pipeline stage and reports each distinct (stage, error)
//                     pair ONCE, so a GL error from the shadow / reflection / planar passes is visible in
//                     DebugLog.txt (WARNING level, also in Release) without flooding it every frame.
//   GLStageLogState - logs the shadow / reflection / planar state whenever it changes.
// ---------------------------------------------------------------------------------------------------------------
static int GLFreeVideoMemoryMB();                                               // Defined below GLStageCheck

// PERFORMANCE: glGetError makes a threaded driver (NVIDIA "threaded optimisation", Mesa glthread) wait for its worker thread, and the checks below run
// several times PER MODEL.  They now run on one frame in 64 only (a mask, not a modulo).  GL error flags are sticky until read, so an error raised on any
// frame is still caught - just reported against the stage checked first on the next checking frame.
static bool s_glStageCheckFrame = true;
static void GLStageCheckBeginFrame()
{
    static uint32_t frame = 0;
    s_glStageCheckFrame = ((frame++ & 63u) == 0u);
}

static void GLStageCheck(const wchar_t* stage)
{
    if (!s_glStageCheckFrame) return;
    static std::set<std::pair<std::wstring, unsigned>> reported;
    for (int guard = 0; guard < 8; ++guard)
    {
        const GLenum err = glGetError();
        if (err == GL_NO_ERROR) break;
        if (reported.insert({ stage, static_cast<unsigned>(err) }).second)
            Debug::logDiagMessage(LogLevel::LOG_WARNING,
                L"[OpenGLRenderer] GL error 0x%04X after stage: %ls (logged once, free VRAM=%d MB)", static_cast<unsigned>(err), stage, GLFreeVideoMemoryMB());
    }
}

// NVIDIA-only free-VRAM readout (GL_NVX_gpu_memory_info); returns -1 when unsupported.
static int GLFreeVideoMemoryMB()
{
    static int supported = -1;
    if (supported < 0)
    {
        supported = 0;
        GLint n = 0;
        glGetIntegerv(GL_NUM_EXTENSIONS, &n);
        for (GLint i = 0; i < n; ++i)
        {
            const char* e = reinterpret_cast<const char*>(glGetStringi(GL_EXTENSIONS, i));
            if (e && strcmp(e, "GL_NVX_gpu_memory_info") == 0) { supported = 1; break; }
        }
        glGetError();
    }
    if (!supported) return -1;
    GLint kb = 0;
    glGetIntegerv(0x9049, &kb);                                                 // GL_GPU_MEM_INFO_CURRENT_AVAILABLE_VIDMEM_NVX
    return static_cast<int>(kb / 1024);
}

static void GLStageLogState(bool shadowsOn, int casters, bool probeOn, bool captureReady, bool planarOn)
{
    static int lastSig = -1;
    const int sig = (shadowsOn ? 1 : 0) | (probeOn ? 2 : 0) | (captureReady ? 4 : 0) | (planarOn ? 8 : 0) | (casters << 4);
    if (sig == lastSig) return;
    lastSig = sig;
    Debug::logDiagMessage(LogLevel::LOG_WARNING,
        L"[OpenGLRenderer] Pipeline state: shadows=%d casters=%d sky probe=%d live capture=%d planar=%d free VRAM=%d MB",
        shadowsOn ? 1 : 0, casters, probeOn ? 1 : 0, captureReady ? 1 : 0, planarOn ? 1 : 0, GLFreeVideoMemoryMB());
}

// ---------------------------------------------------------------------------------------------------------------
// Shadow depth passes + per-frame shadow binding (UBO binding 6, units 8 / 9).
// `lights` MUST be the exact vector uploaded to the GlobalLightBuffer UBO so
// lightShadowInfo[i] lines up with globalLights[i] in ModelPixel.glsl.
// Always uploads the ShadowBuffer UBO (useShadowMap = 0 when shadows are off).
// ---------------------------------------------------------------------------------------------------------------
void OpenGLRenderer::RenderShadowPassGL(const std::vector<LightStruct>& lights)
{
    m_shadowFrame.enabled = false;
    m_shadowFrame.views.clear();

    if (m_shadowResourcesReady && threadManager.threadVars.bLoaderTaskFinished.load())
    {
        // Gather world-space bounding spheres of every shadow-casting mesh.
        // VAOs are created lazily by the main loop below, so a model drawn for the
        // first time casts from its second frame onwards.
        m_shadowCasters.clear();
        m_shadowCasterModels.clear();
        for (int i = 0; i < MAX_SCENE_MODELS; ++i)
        {
            Model& m = scene.scene_models[i];
            if (!m.m_isLoaded || m.bIsDestroyed) continue;
            ModelInfo& mi = m.m_modelInfo;
            if (mi.bIsTransformProxy || mi.bIsTransformOnly || !mi.castShadows) continue;
            if (mi.VAO == 0 || mi.indices.empty()) continue;
            if (!ModelComputeShadowBounds(mi)) continue;

            const float scale[3] = { mi.scale.x, mi.scale.y, mi.scale.z };
            ShadowCaster c{};
            ShadowMakeWorldSphere(mi.shadowBoundsCenter, mi.shadowBoundsRadius, scale, &mi.worldMatrix.m[0][0], c);
            m_shadowCasters.push_back(c);
            m_shadowCasterModels.push_back(i);
        }

        const glm::vec3 cp = myCamera.GetPosition();
        const float camPos[3] = { cp.x, cp.y, cp.z };
        BuildShadowFrame(lights, m_shadowCasters, camPos, m_shadowFrame);
    }

    if (m_shadowFrame.enabled)
    {
        // Save the state the depth passes change.
        GLint prevFBO = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFBO);
        GLint prevVP[4] = { 0, 0, 0, 0 };
        glGetIntegerv(GL_VIEWPORT, prevVP);
        const GLboolean cullWasOn    = glIsEnabled(GL_CULL_FACE);
        const GLboolean scissorWasOn = glIsEnabled(GL_SCISSOR_TEST);

        glDisable(GL_CULL_FACE);                                                // single-sided geometry still casts
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glDepthMask(GL_TRUE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glPolygonOffset(2.0f, 4.0f);                                            // slope-scaled + constant depth bias

        glBindFramebuffer(GL_FRAMEBUFFER, m_shadowFBO);
        glUseProgram(m_shadowProgram);

        for (const ShadowView& view : m_shadowFrame.views)
        {
            const bool isDir = (view.target == SHADOW_TARGET_DIRECTIONAL);
            if (isDir)
                glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, m_shadowDirTex, 0);
            else
                glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, m_shadowLocalTex, 0, view.target);

            const int size = isDir ? m_shadowDirSize : m_shadowLocalSize;
            glViewport(0, 0, size, size);
            glClear(GL_DEPTH_BUFFER_BIT);

            for (size_t c = 0; c < m_shadowCasters.size(); ++c)
            {
                if (!ShadowViewAffectsCaster(view, m_shadowCasters[c])) continue;
                ModelInfo& mi = scene.scene_models[m_shadowCasterModels[c]].m_modelInfo;

                float wlvp[16];
                ShadowMat4Mul(&mi.worldMatrix.m[0][0], view.viewProj, wlvp);
                // Raw row-major upload; GL reads column-major = transpose = column-vector form.
                glUniformMatrix4fv(m_shadowLocWorldLVP, 1, GL_FALSE, wlvp);
                glUniform3f(m_shadowLocScale, mi.scale.x, mi.scale.y, mi.scale.z);

                glBindVertexArray(mi.VAO);
                glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(mi.indices.size()), GL_UNSIGNED_INT, nullptr);
            }
        }

        glBindVertexArray(0);
        glUseProgram(0);
        glDisable(GL_POLYGON_OFFSET_FILL);

        // Restore the main pass.
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFBO));
        glViewport(prevVP[0], prevVP[1], prevVP[2], prevVP[3]);
        if (cullWasOn)    glEnable(GL_CULL_FACE);
        if (scissorWasOn) glEnable(GL_SCISSOR_TEST);
    }

    // ShadowBuffer UBO (binding 6) for this frame.
    {
        ShadowBufferData sb;
        ShadowPackGPU(m_shadowFrame, false, sb);                                // raw row-major for GLSL
        GLuint shadowUBO = m_uniformBuffers[UNIFORM_SHADOW_BUFFER].bufferID;
        if (shadowUBO != 0 && m_uniformBuffers[UNIFORM_SHADOW_BUFFER].isAllocated)
        {
            glBindBuffer(GL_UNIFORM_BUFFER, shadowUBO);
            glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(ShadowBufferData), &sb);
            glBindBuffer(GL_UNIFORM_BUFFER, 0);
            glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_SHADOW_BUFFER, shadowUBO);
        }
    }

    // Units 8 / 9 stay bound for every model drawn this frame (the per-model unbind loop skips them).
    glActiveTexture(GL_TEXTURE0 + TEXTURE_UNIT_SHADOW);
    glBindTexture(GL_TEXTURE_2D, m_shadowDirTex);
    glActiveTexture(GL_TEXTURE0 + TEXTURE_UNIT_LOCAL_SHADOW);
    glBindTexture(GL_TEXTURE_2D_ARRAY, m_shadowLocalTex);
    glActiveTexture(GL_TEXTURE0);
}

// ---------------------------------------------------------------------------------------------------------------
// PlanarPlanGL - registers every reflector's plane for this frame and decides whether the planar array is
// active (see "Planar Reflections" in Lights.h).  Runs BEFORE RenderShadowPassGL so the ShadowBuffer UBO
// already carries the planes.
// ---------------------------------------------------------------------------------------------------------------
void OpenGLRenderer::PlanarPlanGL()
{
    PlanarBeginPlan();

    if (config.myConfig.planarEnabled && threadManager.threadVars.bLoaderTaskFinished.load())
    {
        const glm::vec3 cp = myCamera.GetPosition();
        const float camPos[3] = { cp.x, cp.y, cp.z };
        for (int i = 0; i < MAX_SCENE_MODELS; ++i)
        {
            Model& m = scene.scene_models[i];
            m.m_modelInfo.planarPlaneIndex = -1;
            if (!m.m_isLoaded || m.bIsDestroyed || m.m_modelInfo.bIsTransformProxy || m.m_modelInfo.bIsTransformOnly) continue;
            if (!ModelIsPlanarReflector(m.m_modelInfo)) continue;
            const float scale[3] = { m.m_modelInfo.scale.x, m.m_modelInfo.scale.y, m.m_modelInfo.scale.z };
            ModelPlanarRegister(m.m_modelInfo, &m.m_modelInfo.worldMatrix.m[0][0], scale, camPos);
        }
    }

    if (g_planarFrame.planeCount > 0 && m_planarTex == 0 && !m_planarFailed)
        CreatePlanarResourcesGL();

    GLint vp[4] = { 0, 0, 1, 1 };
    glGetIntegerv(GL_VIEWPORT, vp);
    PlanarFrameBegin(m_planarTex != 0, static_cast<float>(vp[2]), static_cast<float>(vp[3]));
}

inline void OpenGLRenderer::RenderGamePlay(float deltaTime)
{
    if (!bIsInitialized.load()) return;
    if (!threadManager.threadVars.bLoaderTaskFinished.load()) return;

    // Batched 2D: the background blits / starfield queued before the 3D pass must reach the back buffer first, and the 2D state is left so the
    // 3D code below starts from the defaults it expects.
    Flush2D();

    // Restore 3D pipeline states
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    // LH system: use clockwise front faces to match DirectX convention
    if (config.myConfig.BackCulling) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(GL_CW);
    } else {
        glDisable(GL_CULL_FACE);
    }

    glm::vec3 camPos = myCamera.GetPosition();
    glm::mat4 view   = myCamera.GetViewMatrix();
    glm::mat4 proj   = myCamera.GetProjectionMatrix();

    // Animate lights (pulse / flicker / strobe) each frame before uploading
    // the light buffer — mirrors the DX11 and Vulkan render paths.
    lightsManager.AnimateLights(deltaTime);

    auto allLights = lightsManager.GetAllLights();
    int  lightCount = static_cast<int>(allLights.size());
    if (lightCount > LightsManager::DeviceLightLimit()) lightCount = LightsManager::DeviceLightLimit();

    // Upload GlobalLightBuffer UBO BEFORE model draw calls — mirrors DXRenderFrame.cpp approach
    // so that models using ModelPixel.glsl (PBR, UBO-based, binding 3) see correct scene lights
    // on every frame.  The built-in Blinn-Phong shader receives lights via individual uniforms
    // (UploadModelUniformsCached) but this upload ensures parity when PBR is active.
    {
        GlobalLightBuffer glbuf{};
        glbuf.numLights = lightCount;
        // Bulk copy all lights in one pass — replaces the per-element memcpy loop
        #if defined(_WIN64)
            MemoryCopy(allLights.data(), glbuf.lights, static_cast<size_t>(lightCount) * sizeof(LightStruct));
        #else
            for (int i = 0; i < lightCount; ++i)
                memcpy(&glbuf.lights[i], &allLights[i], sizeof(LightStruct));
        #endif

        GLuint uboID = m_uniformBuffers[UNIFORM_GLOBAL_LIGHT_BUFFER].bufferID;
        if (uboID != 0)
        {
            glBindBuffer(GL_UNIFORM_BUFFER, uboID);
            glBufferSubData(GL_UNIFORM_BUFFER, 0, static_cast<GLsizeiptr>(GlobalLightBytes(glbuf.numLights)), &glbuf);
            glBindBuffer(GL_UNIFORM_BUFFER, 0);
            // Re-bind to the correct GLSL binding point so all subsequent draw calls
            // can read it from layout(binding=3) in ModelPixel.glsl.
            glBindBufferBase(GL_UNIFORM_BUFFER, GLSL_BINDING_GLOBAL_LIGHT, uboID);
        }
    }

    GLStageCheckBeginFrame();                                                   // decides whether this frame runs the GL error checks
    GLStageCheck(L"start of RenderGamePlay");

    // Planar reflection planning: registers reflector planes + decides active BEFORE the ShadowBuffer UBO is uploaded.
    PlanarPlanGL();
    GLStageCheck(L"PlanarPlanGL");

    // Scene reflection probe (unit 10).  Must run BEFORE RenderShadowPassGL: that uploads the
    // ShadowBuffer UBO, which carries the reflection scale / mip range.
    UpdateReflectionProbeGL(allLights, deltaTime);
    GLStageCheck(L"UpdateReflectionProbeGL");

    // Shadow depth passes (same light vector/order as the UBO above), then the
    // ShadowBuffer UBO + units 8/9 for the model loop below.
    RenderShadowPassGL(allLights);
    GLStageCheck(L"RenderShadowPassGL");

    // Build view/proj as Matrix4x4 for model info.
    // CONVENTION (must match mi.worldMatrix): all ModelInfo matrices are stored in
    // DX row-vector convention (row-major memory), exactly like the XMMATRIX stubs
    // used by SceneManager.  When the raw bytes of such a matrix are uploaded into a
    // std140 mat4, OpenGL reads them column-major — an implicit transpose — which
    // yields the column-vector matrix ModelVertex.glsl expects (uProj*uView*uWorld*p).
    // GLM stores column-vector matrices in column-major memory, so the DX-convention
    // row-major equivalent has the SAME byte layout: copy element-for-element with
    // matching indices (m[r][c] = view[r][c]).  The previous index-swapped copy
    // (m[r][c] = view[c][r]) produced V^T/P^T in the shader while uWorld arrived
    // correctly, garbling gl_Position and making every model invisible.
    Matrix4x4 viewMat4, projMat4;
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) {
            viewMat4.m[r][c] = view[r][c];
            projMat4.m[r][c] = proj[r][c];
        }
    XMFLOAT3 camPosF3 = { camPos.x, camPos.y, camPos.z };

#if defined(_DEBUG_RENDER_WIREFRAME_)
    glPolygonMode(GL_FRONT_AND_BACK, bWireframeMode ? GL_LINE : GL_FILL);
#endif

    // Draws every scene model with the given camera.  Used by the main pass and by the planar
    // mirror pass (mirrorPass = true skips reflector surfaces and passes dt = 0).
    auto drawModels = [&](const glm::mat4& view, const glm::mat4& proj, const glm::vec3& camPos,
                          const Matrix4x4& viewMat4, const Matrix4x4& projMat4, const XMFLOAT3& camPosF3,
                          bool mirrorPass, float dt)
    {
        for (int i = 0; i < MAX_SCENE_MODELS; ++i)
        {
            if (!scene.scene_models[i].m_isLoaded) continue;
            if (scene.scene_models[i].m_modelInfo.bIsTransformProxy) continue;
            if (scene.scene_models[i].m_modelInfo.vertices.empty()) continue;

            ModelInfo& mi = scene.scene_models[i].m_modelInfo;
            if (mirrorPass && ModelIsPlanarReflector(mi)) continue;                 // a reflector never reflects itself
            mi.fxActive        = false;
            mi.viewMatrix      = viewMat4;
            mi.projectionMatrix = projMat4;
            mi.cameraPosition  = camPosF3;

            // Choose shader: prefer per-model, fall back to renderer's built-in 3D shader
            const bool useBuiltin = (mi.shaderProgram == 0 || mi.shaderProgram == m_3dShaderProgram.programID);
            GLuint prog = useBuiltin ? m_3dShaderProgram.programID : mi.shaderProgram;
            if (prog == 0) {
                scene.scene_models[i].Render(dt);
                continue;
            }

            glUseProgram(prog);

            // ── ConstantBuffer UBO (GLSL binding 0) ──────────────────────────────
            // Upload world/view/proj/camPos/scale per-model so the vertex shader sees
            // the correct transforms.  XMMATRIX = Matrix4x4 in OpenGL builds.
            {
                ConstantBuffer cb{};
                cb.worldMatrix      = mi.worldMatrix;
                cb.viewMatrix       = mi.viewMatrix;
                cb.projectionMatrix = mi.projectionMatrix;
                cb.cameraPosition   = { camPos.x, camPos.y, camPos.z };
                cb.modelScale       = mi.scale;
                GLuint cbUBO = m_uniformBuffers[UNIFORM_VIEW_MATRIX].bufferID;
                if (cbUBO != 0) {
                    glBindBuffer(GL_UNIFORM_BUFFER, cbUBO);
                    glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(ConstantBuffer), &cb);
                    glBindBuffer(GL_UNIFORM_BUFFER, 0);
                }
            }

            // ── MaterialBuffer UBO (GLSL binding 4) ──────────────────────────────
            // Upload PBR material properties and texture-presence flags so the
            // fragment shader samples the correct maps and applies the right colours.
            {
                bool hasDiffuse  = !mi.textureIDs.empty()    && mi.textureIDs[0]    != 0;
                bool hasNormal   = !mi.normalMapIDs.empty()  && mi.normalMapIDs[0]  != 0;
                bool hasMetallic = mi.useMetallicMap         && mi.metallicTexID    != 0;
                bool hasRoughness= mi.useRoughnessMap        && mi.roughnessTexID   != 0;
                bool hasAO       = mi.useAOMap               && mi.aoTexID          != 0;
                bool hasEnv      = mi.useEnvironmentMap      && mi.envTexID         != 0;
                bool hasGloss    = mi.useGlossMap            && mi.glossTexID       != 0;
                bool hasEmissive = mi.useEmissiveMap         && mi.emissiveTexID    != 0;

                // Resolve the first parsed material as active — mirrors DX11 Model::Render()
                // which reads m_materials.begin()->second into the b4 material buffer.
                // Without this the GL path rendered every model with hardcoded white Kd,
                // losing all solid-colour materials and PBR scalars from the importers.
                const Material* srcMat = nullptr;
                if (!scene.scene_models[i].m_materials.empty())
                    srcMat = &(scene.scene_models[i].m_materials.begin()->second);

                GLMaterialUBO mat{};
                if (srcMat)
                {
                    mat.Ka[0] = srcMat->Ka.x; mat.Ka[1] = srcMat->Ka.y; mat.Ka[2] = srcMat->Ka.z;
                    mat.Kd[0] = srcMat->Kd.x; mat.Kd[1] = srcMat->Kd.y; mat.Kd[2] = srcMat->Kd.z;
                    mat.Ks[0] = srcMat->Ks.x; mat.Ks[1] = srcMat->Ks.y; mat.Ks[2] = srcMat->Ks.z;
                    mat.Ns               = srcMat->Ns;
                    mat.Metallic         = srcMat->Metallic;
                    mat.Roughness        = srcMat->Roughness;
                    mat.ReflectionStrength = srcMat->Reflection;
                    mat.EmissiveFactor[0]= srcMat->emissiveFactor.x;
                    mat.EmissiveFactor[1]= srcMat->emissiveFactor.y;
                    mat.EmissiveFactor[2]= srcMat->emissiveFactor.z;
                    mat.EmissiveStrength = srcMat->emissiveStrength * config.myConfig.EmissionScale();
                }
                else
                {
                    // No parsed material — same defaults as the DX11 fallback branch.
                    mat.Ka[0] = 0.1f;  mat.Ka[1] = 0.1f;  mat.Ka[2] = 0.1f;
                    mat.Kd[0] = 0.8f;  mat.Kd[1] = 0.8f;  mat.Kd[2] = 0.8f;
                    mat.Ks[0] = 1.0f;  mat.Ks[1] = 1.0f;  mat.Ks[2] = 1.0f;
                    mat.Ns               = 16.0f;
                    mat.Metallic         = mi.metallic;
                    mat.Roughness        = mi.roughness;
                    mat.ReflectionStrength = mi.reflectionStrength;
                    mat.EmissiveFactor[0]= 0.0f; mat.EmissiveFactor[1] = 0.0f; mat.EmissiveFactor[2] = 0.0f;
                    mat.EmissiveStrength = config.myConfig.EmissionScale();
                }

                // Derive ambient from base colour so each material keeps its own hue.
                // GLTF has no Ka concept — a fraction of Kd is PBR-correct and prevents
                // every material from reading as flat grey (mirrors DX11 Model::Render).
                if (mat.Ka[0] <= 0.0001f && mat.Ka[1] <= 0.0001f && mat.Ka[2] <= 0.0001f)
                {
                    mat.Ka[0] = mat.Kd[0] * 0.15f;
                    mat.Ka[1] = mat.Kd[1] * 0.15f;
                    mat.Ka[2] = mat.Kd[2] * 0.15f;
                }

                mat.useMetallicMap   = hasMetallic  ? 1.0f : 0.0f;
                mat.useRoughnessMap  = hasRoughness ? 1.0f : 0.0f;
                mat.useAOMap         = hasAO        ? 1.0f : 0.0f;
                mat.useEnvMap        = hasEnv       ? 1.0f : 0.0f;
                // NormalScale <= 0 tells the shader to skip normal-map sampling entirely.
                mat.NormalScale      = hasNormal    ? 1.0f : -1.0f;
                // useDiffuseMap: honour the importer's decision (solid-colour materials use
                // Kd directly) but never enable sampling when no texture is bound — the
                // same belt-and-suspenders guard as DX12 RenderDX12 (resource must exist).
                mat.useDiffuseMap    = (mi.useDiffuseMap && hasDiffuse) ? 1.0f : 0.0f;
                mat.useGlossMap      = hasGloss     ? 1.0f : 0.0f;
                mat.useEmissiveMap   = hasEmissive  ? 1.0f : 0.0f;
                mat.receiveShadows   = mi.receiveShadows ? 1.0f : 0.0f;
                // Planar reflection: only reflector surfaces mix in the mirror render (0 = none).
                const bool planarOn  = g_planarFrame.active && mi.planarPlaneIndex >= 0 && ModelIsPlanarReflector(mi);
                mat.planarStrength   = planarOn ? std::clamp(mi.planarStrength, 0.0f, 1.0f) : 0.0f;
                mat.planarIndex      = planarOn ? static_cast<float>(mi.planarPlaneIndex) : 0.0f;

                GLuint matUBO = m_uniformBuffers[UNIFORM_MATERIAL_BUFFER].bufferID;
                if (matUBO != 0 && m_uniformBuffers[UNIFORM_MATERIAL_BUFFER].isAllocated) {
                    glBindBuffer(GL_UNIFORM_BUFFER, matUBO);
                    glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(GLMaterialUBO), &mat);
                    glBindBuffer(GL_UNIFORM_BUFFER, 0);
                }
            }

            // ── EnvBuffer UBO (GLSL binding 5) ───────────────────────────────────
            // Upload per-model environment properties (intensity, tint, Fresnel F0).
            // Mirrors DX11 Model::UpdateEnvironmentBuffer() — uses ModelInfo fields
            // set by SetEnvironmentProperties() or defaulted to safe dielectric values.
            {
                GLEnvUBO env = {};
                env.envIntensity   = mi.envIntensity;
                env.envTint[0]     = mi.envTint.x;
                env.envTint[1]     = mi.envTint.y;
                env.envTint[2]     = mi.envTint.z;
                env.mipLODBias     = mi.mipLODBias;
                env.fresnel0       = mi.fresnel0;
                GLuint envUBO = m_uniformBuffers[UNIFORM_ENVIRONMENT_BUFFER].bufferID;
                if (envUBO != 0 && m_uniformBuffers[UNIFORM_ENVIRONMENT_BUFFER].isAllocated) {
                    glBindBuffer(GL_UNIFORM_BUFFER, envUBO);
                    glBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(GLEnvUBO), &env);
                    glBindBuffer(GL_UNIFORM_BUFFER, 0);
                }
            }

            // ShadowBuffer UBO (GLSL binding 6) is per-FRAME state uploaded once by
            // RenderShadowPassGL(); the per-model receive flag travels in MaterialBuffer.

            // ── Texture bindings + (for built-in) legacy sampler path ─────────────
            GLStageCheck(L"model UBO uploads");
            if (useBuiltin && m_uniforms3D.populated)
                UploadModelUniformsCached(m_uniforms3D, view, proj, camPos, mi.worldMatrix, allLights, lightCount, mi);
            else
                UploadModelUniformsDynamic(prog, view, proj, camPos, mi.worldMatrix, allLights, lightCount, mi);
            GLStageCheck(L"model texture binding");

            // Lazy VAO creation: Upload() leaves VAO=0 so that the VAO is built here
            // on the render thread (render context). VAOs are NOT shared between GL
            // contexts; creating them on the loader context causes an access violation
            // in nvoglv64.dll when the render thread calls glBindVertexArray.
            // VBO/EBO are buffer objects and ARE shared — safe to use here directly.
            if (mi.VAO == 0 && mi.VBO != 0 && !mi.indices.empty()) {
                // Vertex struct layout (OpenGL path, Includes.h non-DX):
                //   float position[3]  → offset  0, 12 bytes
                //   float normal[3]    → offset 12, 12 bytes
                //   float texCoord[2]  → offset 24,  8 bytes
                //   float tangent[4]   → offset 32, 16 bytes  (xyz=tangent, w=handedness for bitangent)
                // Total stride = 48 bytes.  Shader loc 3 expects vec4 (aTangent).
                constexpr GLsizei kStride = (3 + 3 + 2 + 4) * sizeof(float); // 48 bytes
                glGenVertexArrays(1, &mi.VAO);
                glBindVertexArray(mi.VAO);
                glBindBuffer(GL_ARRAY_BUFFER,         mi.VBO);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, mi.EBO);
                glEnableVertexAttribArray(0); glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, kStride, (void*)0);                     // position
                glEnableVertexAttribArray(1); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, kStride, (void*)(3 * sizeof(float)));  // normal
                glEnableVertexAttribArray(2); glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, kStride, (void*)(6 * sizeof(float)));  // texCoord
                glEnableVertexAttribArray(3); glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, kStride, (void*)(8 * sizeof(float)));  // tangent (vec4)
                glBindVertexArray(0);
            }

            GLStageCheck(L"model VAO creation");

            // Bind model's geometry buffers and issue draw call
            if (mi.VAO != 0 && !mi.indices.empty()) {
                glBindVertexArray(mi.VAO);
                glDrawElements(GL_TRIANGLES,
                               static_cast<GLsizei>(mi.indices.size()),
                               GL_UNSIGNED_INT, nullptr);
                glBindVertexArray(0);
                GLStageCheck(L"model glDrawElements");
            }

            glUseProgram(0);
            // Unbind the per-model texture units (t0-t7) to prevent stale bindings.
            // Units 8/9 hold the frame's shadow maps (bound once by RenderShadowPassGL) and stay bound.
            for (int tu = 7; tu >= 0; --tu) {
                glActiveTexture(GL_TEXTURE0 + tu);
                glBindTexture(GL_TEXTURE_2D, 0);
                glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
            }
            glActiveTexture(GL_TEXTURE0);

            scene.scene_models[i].Render(dt);
        }
    };

    // ---- Planar reflection mirror renders (see "Planar Reflections" in Lights.h) ----
    {
        // The planar array must not be bound while one of its layers is the FBO colour attachment.
        glActiveTexture(GL_TEXTURE0 + TEXTURE_UNIT_PLANAR);
        glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
        glActiveTexture(GL_TEXTURE0);

        if (g_planarFrame.active && g_planarFrame.renderThisFrame && m_planarTex != 0)
        {
            GLint mainVP[4] = { 0, 0, 1, 1 };
            glGetIntegerv(GL_VIEWPORT, mainVP);
            GLint prevFBO = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevFBO);
            const GLboolean scissorWasOn = glIsEnabled(GL_SCISSOR_TEST);

            glBindFramebuffer(GL_FRAMEBUFFER, m_planarFBO);
            glViewport(0, 0, m_planarW, m_planarH);
            glDisable(GL_SCISSOR_TEST);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_TRUE);

            const float camArr[3] = { camPos.x, camPos.y, camPos.z };
            for (int plane = 0; plane < g_planarFrame.planeCount; ++plane)
            {
                glFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, m_planarTex, 0, plane);
                glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

                // Mirrored camera: raw float[16] row-vector layout == glm / Matrix4x4 bytes.
                float mv[16], mp[16], rcam[3];
                PlanarBuildCamera(&viewMat4.m[0][0], &projMat4.m[0][0], camArr,
                                  g_planarFrame.planes[plane].n, g_planarFrame.planes[plane].d, false, mv, mp, rcam);
                Matrix4x4 mvM, mpM;
                std::memcpy(&mvM.m[0][0], mv, sizeof(mv));
                std::memcpy(&mpM.m[0][0], mp, sizeof(mp));
                glm::mat4 gv, gp;
                std::memcpy(&gv[0][0], mv, sizeof(mv));
                std::memcpy(&gp[0][0], mp, sizeof(mp));
                drawModels(gv, gp, glm::vec3(rcam[0], rcam[1], rcam[2]), mvM, mpM,
                           XMFLOAT3{ rcam[0], rcam[1], rcam[2] }, true, 0.0f);
            }

            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFBO));
            glViewport(mainVP[0], mainVP[1], mainVP[2], mainVP[3]);
            if (scissorWasOn) glEnable(GL_SCISSOR_TEST);
            g_planarFrame.hasImage = true;
        }

        if (g_planarFrame.active && g_planarFrame.hasImage)
        {
            glActiveTexture(GL_TEXTURE0 + TEXTURE_UNIT_PLANAR);
            glBindTexture(GL_TEXTURE_2D_ARRAY, m_planarTex);
            glActiveTexture(GL_TEXTURE0);
        }
    }

    // ---- Live scene capture into the reflection cube (see "Live scene capture" in Lights.h) ----
    // One face per frame: the face starts as a blit of the sky probe's face, every model is drawn over it
    // with a 90 degree camera at the capture point, and after the sixth face the mips are regenerated.
    if (g_reflectionFrame.active && m_reflTex != 0 && config.myConfig.reflectionLive)
    {
        if (m_capTex == 0 && !m_capFailed)
            CreateCaptureResourcesGL();

        int  capFace = 0;
        bool capLast = false;
        const float capCamArr[3] = { camPos.x, camPos.y, camPos.z };
        if (m_capTex != 0 && ReflectionCaptureNext(deltaTime, capCamArr, capFace, capLast))
        {
            // Unit 10 -> sky while a face of the capture cube is the render target.
            glActiveTexture(GL_TEXTURE0 + TEXTURE_UNIT_SCENE_PROBE);
            glBindTexture(GL_TEXTURE_CUBE_MAP, m_reflTex);
            glActiveTexture(GL_TEXTURE0);

            GLint prevDrawFBO = 0, prevReadFBO = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFBO);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFBO);
            GLint capMainVP[4] = { 0, 0, 1, 1 };
            glGetIntegerv(GL_VIEWPORT, capMainVP);
            const GLboolean capCullWasOn    = glIsEnabled(GL_CULL_FACE);
            const GLboolean capScissorWasOn = glIsEnabled(GL_SCISSOR_TEST);
            const int capSize = m_reflProbe.size;

            // Base: sky face -> capture face.
            glBindFramebuffer(GL_READ_FRAMEBUFFER, m_capReadFBO);
            glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + capFace, m_reflTex, 0);
            glReadBuffer(GL_COLOR_ATTACHMENT0);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_capFBO);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + capFace, m_capTex, 0);
            glDisable(GL_SCISSOR_TEST);
            glBlitFramebuffer(0, 0, capSize, capSize, 0, 0, capSize, capSize, GL_COLOR_BUFFER_BIT, GL_NEAREST);

            // Models over it.  Culling is off: the Y-flipped projection reverses the winding.
            glBindFramebuffer(GL_FRAMEBUFFER, m_capFBO);
            glViewport(0, 0, capSize, capSize);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_TRUE);
            glClear(GL_DEPTH_BUFFER_BIT);
            glDisable(GL_CULL_FACE);

            float capV[16], capP[16];
            const float capNear = std::max(static_cast<float>(config.myConfig.nearPlane), 0.05f);
            const float capFar  = std::max(static_cast<float>(config.myConfig.farPlane), capNear + 1.0f);
            ReflectionCaptureFaceCamera(capFace, g_reflectionCapture.origin, capNear, capFar, false, true, capV, capP);
            Matrix4x4 capVM, capPM;
            std::memcpy(&capVM.m[0][0], capV, sizeof(capV));
            std::memcpy(&capPM.m[0][0], capP, sizeof(capP));
            glm::mat4 capGV, capGP;
            std::memcpy(&capGV[0][0], capV, sizeof(capV));
            std::memcpy(&capGP[0][0], capP, sizeof(capP));
            const glm::vec3 capOrigin(g_reflectionCapture.origin[0], g_reflectionCapture.origin[1], g_reflectionCapture.origin[2]);

            const bool planarWasActive = g_planarFrame.active;                  // screen-space planar mix is meaningless in a cube face
            g_planarFrame.active = false;
            drawModels(capGV, capGP, capOrigin, capVM, capPM,
                       XMFLOAT3{ capOrigin.x, capOrigin.y, capOrigin.z }, false, 0.0f);
            g_planarFrame.active = planarWasActive;

            if (capCullWasOn) glEnable(GL_CULL_FACE);
            if (capScissorWasOn) glEnable(GL_SCISSOR_TEST);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFBO));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFBO));
            glViewport(capMainVP[0], capMainVP[1], capMainVP[2], capMainVP[3]);

            if (capLast)
            {
                glBindTexture(GL_TEXTURE_CUBE_MAP, m_capTex);
                glGenerateMipmap(GL_TEXTURE_CUBE_MAP);
                glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
                g_reflectionCapture.ready = true;
            }
        }

        // Unit 10: the capture cube once a full cycle exists, otherwise the sky cube.
        glActiveTexture(GL_TEXTURE0 + TEXTURE_UNIT_SCENE_PROBE);
        glBindTexture(GL_TEXTURE_CUBE_MAP, (g_reflectionCapture.ready && m_capTex) ? m_capTex : m_reflTex);
        glActiveTexture(GL_TEXTURE0);
    }
    else
    {
        g_reflectionCapture.ready = false;
    }

    GLStageCheck(L"reflection capture / planar passes");

    // ---- Main pass ----
    // The shadow, planar and capture passes all rebind framebuffers and change viewport / mask /
    // cull state.  Each one restores what it touched, but re-assert the main-pass state here so a
    // leak from any of them can never blank the 3D scene.
    glBindFramebuffer(GL_FRAMEBUFFER, MainFramebufferGL());                    // Render Angle canvas, or the window (0)
    glViewport(0, 0, m_renderTargetWidth, m_renderTargetHeight);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_POLYGON_OFFSET_FILL);
    if (config.myConfig.BackCulling) {
        glEnable(GL_CULL_FACE);
        glCullFace(GL_BACK);
        glFrontFace(GL_CW);
    } else {
        glDisable(GL_CULL_FACE);
    }
    glUseProgram(0);
    glBindVertexArray(0);
    glActiveTexture(GL_TEXTURE0);

    GLStageLogState(m_shadowFrame.enabled, static_cast<int>(m_shadowCasters.size()),
                    g_reflectionFrame.active, g_reflectionCapture.ready, g_planarFrame.active);

    drawModels(view, proj, camPos, viewMat4, projMat4, camPosF3, false, deltaTime);

    GLStageCheck(L"main model pass");

#if defined(_DEBUG_RENDER_WIREFRAME_)
    glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// Intro movie rendering helper  (mirrors DX11Renderer::RenderIntroMovie)
// ---------------------------------------------------------------------------------------------------------------
inline void OpenGLRenderer::RenderIntroMovie()
{
    if (!moviePlayer.IsPlaying() && !(gameplayPlaybackActive && moviePlayer.IsPaused())) return;

    // Advance the movie to the current frame (mirrors DX11 UpdateFrame call)
    moviePlayer.UpdateFrame();

    DrawIntroMovieFrame();
}

// ---------------------------------------------------------------------------------------------------------------
// RenderFrame  —  main render loop (mirrors DXRenderFrame.cpp / VULKAN_RenderFrame.cpp)
// ---------------------------------------------------------------------------------------------------------------
void OpenGLRenderer::RenderFrame()
{
    if (g_cpgeRenderHalt.load()) { std::this_thread::sleep_for(std::chrono::milliseconds(4)); return; }   // the critical error alert owns the screen
    moviePlayer.ProcessMovieRequest();
    // ---- Safety guards ----
    // The "context exists" check is per-platform: Windows keeps the HGLRC in
    // renderingContext, Linux in glxContext, Android in eglContext.
    if (bHasCleanedUp || !HasPlatformGLContext())
        return;

#if defined(RENDERER_IS_THREAD)
    // Make the OpenGL context current in THIS render thread.
    // Initialize() released it from the main thread so we own it here.
    if (!MakePlatformContextCurrent()) return;
#endif

    if (threadManager.threadVars.bIsShuttingDown.load() ||
        bIsMinimized.load()                             ||
        threadManager.threadVars.bIsResizing.load()     ||
        !bIsInitialized.load())
        return;

    ThreadLockHelper exclusiveLock(threadManager, renderFrameLockName, 50);
    if (!exclusiveLock.IsLocked()) return;

    if (threadManager.threadVars.bIsRendering.load()) return;

    try
    {
        exceptionHandler.RecordFunctionCall("OpenGLRenderer::RenderFrame");
        threadManager.threadVars.bIsRendering.store(true);

        #if defined(_DEBUG) && defined(_DEBUG_RENDERER_)
            FLOAT clearR = 0.01f, clearG = 0.01f, clearB = 0.01f;
        #else
            FLOAT clearR = 0.0f, clearG = 0.0f, clearB = 0.0f;
        #endif

        ThreadStatus status = threadManager.GetThreadStatus(THREAD_RENDERER);
        while (((status == ThreadStatus::Running) || (status == ThreadStatus::Paused)) &&
            (!threadManager.threadVars.bIsShuttingDown.load()))
        {
            status = threadManager.GetThreadStatus(THREAD_RENDERER);
            if (status == ThreadStatus::Paused) {
                threadManager.threadVars.bIsRendering.store(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            if (threadManager.threadVars.bIsResizing.load() || bIsMinimized.load()) {
                threadManager.threadVars.bIsRendering.store(false);
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }

            threadManager.threadVars.bIsRendering.store(true);

            // One shared pacing policy on every backend, independent of quality and VSync.
            // This waits only for unused time since the preceding frame, never another
            // full interval after rendering. Native present/fence waits remain authoritative.
            static FramePacer framePacer;
            framePacer.Wait(config.myConfig.vectorTargetFps);

            Reset2DFrameState();    // batched 2D: drop anything an aborted frame left queued, forget the bound 2D state (before the text cache may delete textures)
            EvictStaleTextCache();  // advance frame counter; evict unused text textures

            // ---- Delta time ----
            auto  now      = std::chrono::steady_clock::now();
            float rawDelta = std::chrono::duration<float>(now - lastFrameTime).count();

            // Simple 8-frame weighted smoothing
            static float history[8] = {};
            static int   histIdx    = 0;
            history[histIdx] = std::clamp(rawDelta, 1.0f / 120.0f, 1.0f / 10.0f);
            histIdx = (histIdx + 1) & 7;                                        // % 8 as a mask (histIdx is never negative)
            // Weights (i + 1) / 8 for the 8 newest frames are constants, and so is their sum (36 / 8 = 4.5): no divide in the loop.
            static constexpr float kHistWeight[8] = { 0.125f, 0.25f, 0.375f, 0.5f, 0.625f, 0.75f, 0.875f, 1.0f };
            float weightedSum = 0.0f;
            const float totalWeight = 4.5f;
            for (int i = 0; i < 8; ++i)
                weightedSum += history[(histIdx - 1 - i + 8) & 7] * kHistWeight[i];     // index is 0..14 before the mask, never negative
            float deltaTime = std::clamp(weightedSum / totalWeight, 0.001f, 0.1f);
            lastFrameTime   = now;

            // 60 fps recording gate (METAL_DESIGN.md §8): publish this frame's
            // smoothed delta to the lock-free gate state once per frame.  The
            // gate maintains the start/stop sustain timers from it; the
            // CaptureFrame site below consumes a latched stop request.
            // Only the MANUAL recorder (screenRecorder: HOME / Game Menu) is
            // gated in this project: gameplayRecorder is the automatic
            // high-score archive (ArcadeReplay.inl), which must cover the whole
            // run however heavy the game is, so it never trips the stop rule.
            RecordingGate::Update(deltaTime, config.myConfig.vectorTargetFps,
                                  screenRecorder.IsRecording());

            #if defined(_DEBUG)
                const bool bCollectTiming = (scene.stSceneType == SceneType::SCENE_GAMETITLE) && IsTimingCaptureActive();
                const auto timingFrameStart = std::chrono::steady_clock::now();
                auto timingPhaseStart = timingFrameStart;
                Renderer::RenderTimingSample timingSample = {};
                timingSample.d2dAvailable = true;
                timingSample.screenRecorderActive = screenRecorder.IsRecording();
                auto timingMs = [](const std::chrono::steady_clock::time_point& start,
                                   const std::chrono::steady_clock::time_point& end) -> double {
                    return std::chrono::duration<double, std::milli>(end - start).count();
                };
            #endif

            #ifdef __USE_SCRIPT_MANAGER__
                scriptManager.Update(deltaTime);
            #endif

            myCamera.UpdateJumpAnimation();

            // ---- WGL/GLX context rebind after window resize / mode change ----
            // SetFullExclusive / SetWindowedScreen set m_pendingContextRebind to signal that
            // the window surface dimensions changed.  WGL requires the context to be unbound
            // and rebound on the render thread for the drawable size to update on some drivers.
            // This MUST be done on the render thread (the only thread that owns the context).
            #if defined(RENDERER_IS_THREAD)
                RebindPlatformContext();
            #endif

            // ---- Determine render dimensions from the renderer's actual back-buffer size. ----
            // iOrigWidth/iOrigHeight are set by Resize() (or SetFullExclusive → SetFullScreen)
            // and always reflect the true framebuffer size regardless of display mode.
            // Previously, the fullscreen path read winMetrics.monitorFullArea (OS monitor rect),
            // which can be stale after a mode switch (reporting native resolution while the
            // framebuffer is at a non-native configured resolution) and caused glViewport to
            // disagree with the 2D blitting code that always uses iOrigWidth x iOrigHeight.
            // Using these members directly keeps both coordinate spaces in sync for all modes.
            SyncRenderAngleGL();                                        // Render Angle: iOrig = canvas, canvas FBO bound (no-op at 0 deg)
            RenderAngle::SetShown(m_angle);                             // the angle on screen now: the pointer mapping follows it
            int renderW = iOrigWidth;
            int renderH = iOrigHeight;
            glViewport(0, 0, renderW, renderH);
            m_renderTargetWidth  = renderW;
            m_renderTargetHeight = renderH;

            // ---- Clear buffers ----
            glClearColor(clearR, clearG, clearB, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

            // ---- Background images (scene-aware, before 3D) ----
            RenderBackgroundImage();

            // ---- Starfield background pass (before 3D models so geometry renders on top) ----
            fxManager.RenderBackground();

            // ---- Fireworks pass (before 3D models so geometry renders on top of fireworks) ----
            fxManager.RenderFireworks();

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterBackground = std::chrono::steady_clock::now();
                    timingSample.backgroundPrePassMs = timingMs(timingPhaseStart, timingAfterBackground);
                    timingSample.backgroundPrePass = true;
                    timingPhaseStart = timingAfterBackground;
                }
            #endif

            // ---- Scene-specific 3D rendering ----
            switch (scene.stSceneType)
            {
                #if defined(_DEBUG)
                    case SceneType::SCENE_EXPERIMENT:
                        break;
                #endif

                case SceneType::SCENE_INTRO:
                    break;

                case SceneType::SCENE_GAMETITLE:
                    if (threadManager.threadVars.bLoaderTaskFinished.load()) {
                        // Background image is blitted by RenderBackgroundImage() before the
                        // starfield pass so the zoom lands under the stars, not on top of them
                        int iModelID = scene.FindParentModelID(SplashShipName);
                        if (scene.modelAnimator.IsAnimationPlaying(iModelID))
                            scene.modelAnimator.UpdateAnimations(deltaTime);
                        RenderGamePlay(deltaTime);
                    }
                    break;

                case SceneType::SCENE_GAMEPLAY:
                {
                    int iModelID = scene.FindParentModelID(ShipName1);
                    if (scene.modelAnimator.IsAnimationPlaying(iModelID))
                        scene.modelAnimator.UpdateAnimations(deltaTime);
                    RenderGamePlay(deltaTime);
                    break;
                }

                default: break;
            }

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfter3D = std::chrono::steady_clock::now();
                    timingSample.commandRecordMs = timingMs(timingPhaseStart, timingAfter3D);
                    timingPhaseStart = timingAfter3D;
                }
            #endif

            // ---- 2D scene overlays (rendered after 3D so they appear in front) ----
            switch (scene.stSceneType)
            {
                case SceneType::SCENE_INTRO:
                    if (moviePlayer.IsPlaying())
                        RenderIntroMovie(); // also draws the video frame to the D2D overlay    

                    /* if (m_d2dTextures[int(BlitObj2DIndexType::IMG_SPLASH1)]) {
                        if (fxManager.IsImageZoomActive(int(BlitObj2DIndexType::IMG_SPLASH1)))
                            fxManager.RenderZoomedImage(int(BlitObj2DIndexType::IMG_SPLASH1), 0, 0, iOrigWidth, iOrigHeight);
                        else
                            Blit2DObjectToSize(BlitObj2DIndexType::IMG_SPLASH1, 0, 0, iOrigWidth, iOrigHeight);
                    } */
                    break;

                case SceneType::SCENE_INTRO_MOVIE:
                    if (moviePlayer.IsPlaying())
                       RenderIntroMovie();
   
                    break;

                case SceneType::SCENE_GAMETITLE:
                {
                    // Always call — no-op when no effects active; lets graceful fade-outs
                    // complete even after loading finishes (mirrors DX11 behavior)
                    fxManager.RenderLoadingText();

                    // TSOO image composites ON TOP of all 3D model and starfield rendering —
                    // blit here after RenderGamePlay so it appears as a 2D foreground overlay
                    if (threadManager.threadVars.bLoaderTaskFinished.load() &&
                        m_2dTextures[int(BlitObj2DIndexType::IMG_TSOO)].isLoaded)
                    {
                        // >> 1 halves exactly for the usual case; on a window smaller than the image (negative) it rounds down instead of toward 0: at most 1 px.
                        int startX = (iOrigWidth  - 536) >> 1; // Centered horizontally
                        int startY = (iOrigHeight - 466) >> 1; // Centered vertically
                        if (fxManager.IsImageFadeStrobeActive(BlitObj2DIndexType::IMG_TSOO))
                            fxManager.RenderImageFadeStrobe(BlitObj2DIndexType::IMG_TSOO, startX, startY, 536, 466);
                        else
                            Blit2DObjectToSize(BlitObj2DIndexType::IMG_TSOO, startX, startY, 536, 466);
                    }
                    break;
                }

                case SceneType::SCENE_GAMEPLAY:
                    // Loading image blit is handled by RenderBackgroundImage(); only render loading text here
                    if (!threadManager.threadVars.bLoaderTaskFinished.load() ||
                        fxManager.HasActiveLoadingTextEffects())
                        fxManager.RenderLoadingText();
                    break;

                default: break;
            }

            // ---- FX: 2D overlay effects (scrollers, particles, text) ----
            fxManager.Render2D();

            // Optional app-supplied 2D overlay (e.g. a game drawing its vector graphics with MyVectorRender, see VectorRender.h); no-op when unset.
            if (gameplayPlaybackActive) RenderIntroMovie();
            LoadingScreen::Draw(*this, iOrigWidth, iOrigHeight);      // animated loading scene (only while loading)
            if (g_Overlay2DCallback) g_Overlay2DCallback(*this, iOrigWidth, iOrigHeight);

            // ---- FPS / debug info display ----
            // Shared frame counter (SystemInfo.h): ticked every frame so the console /about stays current.
            fps = SysDebugFrame(iOrigWidth, iOrigHeight);

            // F2 debug overlay: version, platform, render system and live values (shared text builder).
            if (USE_FPS_DISPLAY && config.myConfig.showDebugInfo)
            {
                #if defined(_WIN32) || defined(_WIN64)
                    const glm::vec3 coords = myCamera.GetPosition();
                    const float dbgFontSize = std::clamp(static_cast<float>(renderH) / 108.0f, 8.0f, 12.0f);
                    DrawMyText(SysDebugInfoTextW(myMouseCoords.x, myMouseCoords.y,
                        coords.x, coords.y, coords.z,
                        myCamera.m_yaw, myCamera.m_pitch, lightsManager.GetLightCount()),
                        Vector2(5.0f, 5.0f), MyColor(255, 255, 255, 255), dbgFontSize);
                #endif
            }

            // ---- Debug OSD (F2 toggle notification) ----
            if (bDebugOSDActive)
            {
                float osdElapsed = std::chrono::duration<float>(
                    std::chrono::steady_clock::now() - debugOSDStartTime).count();
                if (osdElapsed < 5.0f) {
                    std::wstring osdMsg = config.myConfig.showDebugInfo
                        ? L"=> Debug Info: ENABLED"
                        : L"=> Debug Info: DISABLED";
                    DrawMyText(osdMsg, Vector2(10.0f, 80.0f), MyColor(255, 220, 0, 255), 14.0f);
                } else {
                    bDebugOSDActive = false;
                }
            }

            #if defined(_DEBUG)
                if (bTimingOSDActive)
                {
                    float timingOsdElapsed = std::chrono::duration<float>(
                        std::chrono::steady_clock::now() - timingOSDStartTime).count();
                    if (timingOsdElapsed < 5.0f)
                        DrawMyText(timingOSDMessage, Vector2(10.0f, 104.0f), MyColor(255, 220, 0, 255), 14.0f);
                    else
                        bTimingOSDActive = false;
                }
            #endif

            // ---- Loading spinner (fallback when loading text effects are inactive) ----
            if (!threadManager.threadVars.bLoaderTaskFinished.load())
            {
                delay++;
                if (delay > 3) { loadIndex = (loadIndex + 1) % 9; delay = 0; }
                // Animated circle texture (sprite sheet: 9 valid frames of 32x32,
                // frame 9 skipped — one frame in the sheet is corrupt/invalid).
                if (m_2dTextures[int(BlitObj2DIndexType::BG_LOADER_CIRCLE)].isLoaded) {
                    iPosX = loadIndex << 5;
                    Blit2DObjectAtOffset(BlitObj2DIndexType::BG_LOADER_CIRCLE,
                        iOrigWidth - 34, iOrigHeight - 49, iPosX, 0, 32, 32);
                }
            }

            // ---- Renderer info overlay (bottom-right corner) ----
            // Format mirrors DX11: "CPGE Windows OpenGL v0.0.1370"
            #if defined(_WIN32) || defined(_WIN64)
                if (USE_RENDERER_INFO && !scene.bSceneSwitching)
                {
                    bool riShow = (scene.stSceneType == SceneType::SCENE_GAMETITLE  ||
                                scene.stSceneType == SceneType::SCENE_GAMEPLAY   ||
                                scene.stSceneType == SceneType::SCENE_INTRO      ||
                                scene.stSceneType == SceneType::SCENE_INTRO_MOVIE||
                                scene.stSceneType == SceneType::SCENE_GAMEOVER);
                    #if defined(_DEBUG)
                        riShow = riShow || (scene.stSceneType == SceneType::SCENE_EXPERIMENT);
                    #endif

                    if (riShow) {
                        // OpenGL version string is slightly smaller than DX11/Vulkan
                        const float riFontSize = std::clamp(
                            static_cast<float>(iOrigHeight) / 86.0f, 8.0f, 12.0f);

                        const std::wstring& riText = SysVersionTagW();

                        int tw = 0, th = 0;
                        GLuint riTex = RenderTextToTexture(riText, L"Arial", riFontSize,
                            MyColor(220, 220, 220, 255), tw, th);
                        if (riTex) {
                            // Align to bottom-right corner, 4 px inset from each edge
                            Render2DQuad(riTex,
                                iOrigWidth  - tw - 4,
                                iOrigHeight - th - 2,
                                tw, th, 0, 0, tw, th, MyColor(255, 255, 255, 255), false, tw, th);
                            FlushBatch2D();                     // the queued quad still reads riTex: draw it before the texture goes
                            glDeleteTextures(1, &riTex);
                        }
                    }
                }
            #endif

            // ---- GUI rendering ----
            // Rendered after 3D so windows always appear in front of scene geometry.
            guiManager.Render();

            // Console window rendering is now handled by GUIManager::Render()
            // via the GUIWindow::onCustomRender callback set in ConsoleWindow::CreateInGUIManager().

            // ---- Custom cursor ----
            if (m_2dTextures[int(BlitObj2DIndexType::BLIT_ALWAYS_CURSOR)].isLoaded)
                Blit2DObject(BlitObj2DIndexType::BLIT_ALWAYS_CURSOR,
                    static_cast<int>(myMouseCoords.x),
                    static_cast<int>(myMouseCoords.y));

            // ---- REC indicator (blinking) ----
            if (screenRecorder.IsRecording())
            {
                static int recBlinkCounter = 0;
                recBlinkCounter = (recBlinkCounter + 1) % 60;
                if (recBlinkCounter < 30) {
                    DrawMyText(L"* REC",
                        Vector2(static_cast<float>(renderW) - 80.0f, 9.0f),
                        MyColor::Red(), 18.0f);
                }
            }

            // ---- FX: fullscreen effects (fades, starfield, tunnel) ----
            // Rendered LAST (after GUI and console) so fades overlay EVERYTHING including the
            // console window — mirrors DXRenderFrame.cpp where fxManager.Render() executes
            // after D2D EndDraw (which contains all GUI/console content).
            fxManager.Render();


            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingAfterOverlay = std::chrono::steady_clock::now();
                    timingSample.d2dOverlayMs = timingMs(timingPhaseStart, timingAfterOverlay);
                    timingPhaseStart = timingAfterOverlay;
                }
            #endif

            // ---- Present frame ----
            // ---- Screen recorder: capture back-buffer BEFORE Present (mirrors DX11 behaviour) ----
            // Runs on every platform (the OpenGL CaptureFrame overload is
            // declared for __USE_OPENGL__ on Windows and Linux); it is a
            // no-op while neither recorder is running.
            //
            // 60 fps recording gate (METAL_DESIGN.md §8): if the render thread's sustained
            // frame time tripped the stop rule, finalise the MANUAL recording now (a valid
            // file, one-shot log; the menu label flips back via the main loop's
            // ConsumeStateChanged() poll).  The high-score archive (gameplayRecorder) is
            // deliberately left running - see RecordingGate::Update above.
            Flush2D();              // batched 2D: everything queued this frame reaches the back buffer before it is captured / presented
            if (RecordingGate::ConsumeStopRequest() && screenRecorder.IsRecording())
            {
                screenRecorder.StopRecording();
                debug.logLevelMessage(LogLevel::LOG_WARNING, L"[REC] Frame budget exceeded while recording — recording stopped, file finalised.");
            }
            // Render Angle: rotate the canvas into the window, then record the WINDOW (what the player sees).
            PresentRenderAngleGL();
            const int capW = (m_angle != 0) ? m_anglePhysW : renderW;
            const int capH = (m_angle != 0) ? m_anglePhysH : renderH;
            if (screenRecorder.IsRecording() || gameplayRecorder.IsRecording())
                screenRecorder.CaptureFrame(static_cast<UINT>(capW), static_cast<UINT>(capH));
            if (gameplayRecorder.IsRecording()) gameplayRecorder.CaptureFrame(static_cast<UINT>(capW), static_cast<UINT>(capH));

            PresentPlatformFrame();

            #if defined(_DEBUG)
                if (bCollectTiming)
                {
                    const auto timingFrameEnd = std::chrono::steady_clock::now();
                    timingSample.presentMs = timingMs(timingPhaseStart, timingFrameEnd);
                    timingSample.totalMs = timingMs(timingFrameStart, timingFrameEnd);
                    RecordTimingSample(timingSample);
                }
            #endif

            // ---- Frame counter ----
            ++frameCount;

        } // end while

        threadManager.threadVars.bIsRendering.store(false);
    }
    catch (const std::exception& e)
    {
        threadManager.threadVars.bIsRendering.store(false);
        debug.logLevelMessage(LogLevel::LOG_ERROR, L"[RENDERFRAME] Exception: " +
            std::wstring(e.what(), e.what() + strlen(e.what())));
        exceptionHandler.LogException(e, "OpenGLRenderer::RenderFrame");
    }
}

#pragma warning(pop)

// ---------------------------------------------------------------------------------------------------------------
// Render Angle (see RenderAngle.h) - OpenGL path, shared by Windows / Linux / macOS (Android / iOS latch 0, so none
// of this ever runs there).
// ---------------------------------------------------------------------------------------------------------------

// Top of every frame.  Every resize / display-mode path writes the PHYSICAL drawable size into iOrigWidth /
// iOrigHeight.  This function then publishes the canvas size instead, so whenever iOrig no longer matches the canvas
// it last published a resize has happened and that value is adopted as the new physical size.  Steady state: two
// compares + one glBindFramebuffer.  The FBO is rebuilt only after a size change.
void OpenGLRenderer::SyncRenderAngleGL()
{
    // LIVE change (the Video tab previews the angle as it is chosen; Close puts the old one back).  Drop the canvas and the rotate program
    // (the angle is compiled into it).  If the picture WAS rotated, iOrig still holds the canvas: put the physical size back first, so the
    // rebuild below (or the plain unrotated frame) starts from the real drawable size.
    if (m_angle != RenderAngle::Mode())
    {
        const bool wasRotated = (m_angle != 0);
        ReleaseRenderAngleGL();
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (wasRotated && m_anglePhysW > 0 && m_anglePhysH > 0)
        {
            iOrigWidth  = m_anglePhysW;
            iOrigHeight = m_anglePhysH;
            m_renderTargetWidth  = m_anglePhysW;
            m_renderTargetHeight = m_anglePhysH;
        }
        m_angle = RenderAngle::Mode();                                          // angle + base-resolution bit
        if (m_angle == 0 && iOrigWidth > 0 && iOrigHeight > 0)
            myCamera.UpdateResolution(static_cast<uint32_t>(iOrigWidth), static_cast<uint32_t>(iOrigHeight), static_cast<float>(iOrigWidth) / static_cast<float>(iOrigHeight));
    }
    if (m_angle == 0) return;

    if (!m_angleFBO || iOrigWidth != m_angleCanvasW || iOrigHeight != m_angleCanvasH)
    {
        m_anglePhysW = (std::max)(1, static_cast<int>(iOrigWidth));
        m_anglePhysH = (std::max)(1, static_cast<int>(iOrigHeight));
        RenderAngle::SetPresentSize(m_anglePhysW, m_anglePhysH);                // for the pointer mapping (Linux / macOS)
        int cw = 0, ch = 0;
        RenderAngle::CanvasSize<int>(m_anglePhysW, m_anglePhysH, cw, ch);

        ReleaseRenderAngleGL();                                                 // old canvas (program + VAO are rebuilt lazily by the present pass)
        glGenTextures(1, &m_angleTex);
        glBindTexture(GL_TEXTURE_2D, m_angleTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cw, ch, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);       // texelFetch only - no filtering
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, 0);

        glGenRenderbuffers(1, &m_angleDepthRB);
        glBindRenderbuffer(GL_RENDERBUFFER, m_angleDepthRB);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, cw, ch);     // the main pass uses depth + stencil
        glBindRenderbuffer(GL_RENDERBUFFER, 0);

        glGenFramebuffers(1, &m_angleFBO);
        glBindFramebuffer(GL_FRAMEBUFFER, m_angleFBO);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_angleTex, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m_angleDepthRB);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        {
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"[OpenGLRenderer] Render Angle canvas %dx%d incomplete - rendering unrotated.", cw, ch);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            ReleaseRenderAngleGL();
            m_angle = RenderAngle::Disable();                                   // no canvas: angle AND base resolution off for this run
            return;                                                             // iOrig keeps the physical size
        }

        m_angleCanvasW = cw;
        m_angleCanvasH = ch;
        iOrigWidth  = cw;
        iOrigHeight = ch;
        m_renderTargetWidth  = cw;
        m_renderTargetHeight = ch;
        // Camera gets the canvas aspect (portrait at 90 / 270); config.myConfig.aspectRatio stays the physical display's.
        myCamera.UpdateResolution(static_cast<uint32_t>(cw), static_cast<uint32_t>(ch), static_cast<float>(cw) / static_cast<float>(ch));
    }

    glBindFramebuffer(GL_FRAMEBUFFER, m_angleFBO);                              // the whole frame draws into the canvas
}

// Rotated copy of the canvas into the window framebuffer (0).  Runs after Flush2D() and BEFORE the recorders read
// the window, so recordings show the rotated picture.  One full-screen triangle with texelFetch (canvas and window have
// the same pixel count).  Both framebuffers use GL's bottom-left origin - see the OpenGL table in RenderAngle.h.
void OpenGLRenderer::PresentRenderAngleGL()
{
    if (m_angle == 0 || !m_angleFBO) return;

    if (!m_angleProg)
    {
        static const char* kVS =
            "#version 330 core\n"
            "void main()\n"
            "{\n"
            "    vec2 uv = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
            "    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);\n"
            "}\n";
        std::string fs =
            "#version 330 core\n"
            "#define ANGLE " + std::to_string(m_angle & 3) + "\n"
            "uniform sampler2D uCanvas;\n"
            "uniform vec4 uRect;\n"                                            // picture rectangle: x, y (from the BOTTOM), w, h in window pixels; w <= 0: unscaled
            "out vec4 fragColor;\n"
            "void main()\n"
            "{\n"
            "    ivec2 sz = textureSize(uCanvas, 0);\n"
            "    if (uRect.z > 0.0)\n"                                         // BASE RESOLUTION: letterboxed bilinear scale (4 texelFetch)
            "    {\n"
            "        vec2 uv = (gl_FragCoord.xy - uRect.xy) / uRect.zw;\n"      // bottom-left origin for window AND canvas (see RenderAngle.h)
            "        if (uv.x < 0.0 || uv.y < 0.0 || uv.x >= 1.0 || uv.y >= 1.0) { fragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
            "#if ANGLE == 1\n"
            "        vec2 st = vec2(1.0 - uv.y, uv.x);\n"
            "#elif ANGLE == 2\n"
            "        vec2 st = vec2(1.0 - uv.x, 1.0 - uv.y);\n"
            "#elif ANGLE == 3\n"
            "        vec2 st = vec2(uv.y, 1.0 - uv.x);\n"
            "#else\n"
            "        vec2 st = uv;\n"
            "#endif\n"
            "        vec2 q = st * vec2(sz) - 0.5;\n"
            "        ivec2 q0 = ivec2(floor(q)); vec2 f = q - vec2(q0);\n"
            "        ivec2 mx = sz - 1;\n"
            "        ivec2 a = clamp(q0, ivec2(0), mx), b = clamp(q0 + 1, ivec2(0), mx);\n"
            "        vec4 c00 = texelFetch(uCanvas, ivec2(a.x, a.y), 0), c10 = texelFetch(uCanvas, ivec2(b.x, a.y), 0);\n"
            "        vec4 c01 = texelFetch(uCanvas, ivec2(a.x, b.y), 0), c11 = texelFetch(uCanvas, ivec2(b.x, b.y), 0);\n"
            "        fragColor = mix(mix(c00, c10, f.x), mix(c01, c11, f.x), f.y);\n"
            "        return;\n"
            "    }\n"
            "    ivec2 p  = ivec2(gl_FragCoord.xy);\n"                          // exact 1:1 copy, rotated by ANGLE (0 = plain copy)
            "#if ANGLE == 1\n"
            "    ivec2 c = ivec2(sz.x - 1 - p.y, p.x);\n"                       // 90 CW : canvas top -> window right
            "#elif ANGLE == 2\n"
            "    ivec2 c = ivec2(sz.x - 1 - p.x, sz.y - 1 - p.y);\n"
            "#elif ANGLE == 3\n"
            "    ivec2 c = ivec2(p.y, sz.y - 1 - p.x);\n"                       // 270 CW: canvas top -> window left
            "#else\n"
            "    ivec2 c = p;\n"
            "#endif\n"
            "    fragColor = texelFetch(uCanvas, c, 0);\n"
            "}\n";
        m_angleProg = CreateShaderProgram(kVS, fs);
        if (!m_angleProg) return;
        glUseProgram(m_angleProg);
        glUniform1i(glGetUniformLocation(m_angleProg, "uCanvas"), 0);
        m_angleRectLoc = glGetUniformLocation(m_angleProg, "uRect");
        if (!m_angleVAO) glGenVertexArrays(1, &m_angleVAO);
    }

    // Save the state the copy changes so the next frame starts exactly as on the unrotated path.
    const GLboolean depthOn   = glIsEnabled(GL_DEPTH_TEST);
    const GLboolean blendOn   = glIsEnabled(GL_BLEND);
    const GLboolean cullOn    = glIsEnabled(GL_CULL_FACE);
    const GLboolean scissorOn = glIsEnabled(GL_SCISSOR_TEST);
    GLint prevProg = 0, prevVAO = 0, prevTex = 0, prevActive = 0;
    glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVAO);
    glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActive);
    glActiveTexture(GL_TEXTURE0);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, m_anglePhysW, m_anglePhysH);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(m_angleProg);
    {   // base resolution: the letterboxed picture rectangle in window pixels, y measured from the BOTTOM for GL (w = 0: the unscaled exact copy)
        const RenderAngle::Layout lay = RenderAngle::GetLayout(m_anglePhysW, m_anglePhysH, m_angle);
        glUniform4f(m_angleRectLoc, static_cast<float>(lay.rectX), static_cast<float>(m_anglePhysH - lay.rectY - lay.rectH),
                    lay.scaled ? static_cast<float>(lay.rectW) : 0.0f, static_cast<float>(lay.rectH));
    }
    glBindTexture(GL_TEXTURE_2D, m_angleTex);
    glBindVertexArray(m_angleVAO);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    glBindVertexArray(static_cast<GLuint>(prevVAO));
    glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));
    glActiveTexture(static_cast<GLenum>(prevActive));
    glUseProgram(static_cast<GLuint>(prevProg));
    if (depthOn)   glEnable(GL_DEPTH_TEST);
    if (blendOn)   glEnable(GL_BLEND);
    if (cullOn)    glEnable(GL_CULL_FACE);
    if (scissorOn) glEnable(GL_SCISSOR_TEST);
    // Framebuffer 0 stays bound for the recorder's glReadPixels and the swap; SyncRenderAngleGL() rebinds the canvas
    // at the top of the next frame.
}

// Frees the canvas FBO / texture / depth.  The program + VAO are freed too (Cleanup() and failure paths); a resize
// only needs a new canvas, but they are cheap to rebuild and this keeps one release path.
void OpenGLRenderer::ReleaseRenderAngleGL()
{
    if (m_angleFBO)     { glDeleteFramebuffers(1, &m_angleFBO);      m_angleFBO     = 0; }
    if (m_angleTex)     { glDeleteTextures(1, &m_angleTex);          m_angleTex     = 0; }
    if (m_angleDepthRB) { glDeleteRenderbuffers(1, &m_angleDepthRB); m_angleDepthRB = 0; }
    if (m_angleProg)    { glDeleteProgram(m_angleProg);              m_angleProg    = 0; }
    if (m_angleVAO)     { glDeleteVertexArrays(1, &m_angleVAO);      m_angleVAO     = 0; }
    m_angleCanvasW = m_angleCanvasH = 0;
}

#endif // __USE_OPENGL__
