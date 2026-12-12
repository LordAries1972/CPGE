// Suppress Includes.h global math stubs — this file defines its own local stubs below.
#define CPGE_MATH_STUBS_DEFINED
#include "Includes.h"
#include "SceneManager.h"
#include "ExceptionHandler.h"

// ── Non-DirectX math stubs ────────────────────────────────────────────────────
// When building without DX11/DX12, supply minimal XM-function equivalents so
// the animation code compiles unchanged.  On DX builds the real functions from
// DirectXMath.h take precedence because this block is compiled away.
// Windows+Vulkan also uses DirectXMath, so exclude those builds too.
#if !defined(__USE_DIRECTX_11__) && !defined(__USE_DIRECTX_12__) && !(defined(__USE_VULKAN__) && defined(PLATFORM_WINDOWS))
#include <cmath>

struct XMFLOAT4X4 {
    union {
        struct { float _11,_12,_13,_14, _21,_22,_23,_24, _31,_32,_33,_34, _41,_42,_43,_44; };
        float m[4][4];
    };
    XMFLOAT4X4() { for(int i=0;i<4;i++) for(int j=0;j<4;j++) m[i][j]=(i==j)?1.f:0.f; }
};

#ifndef XM_PIDIV2
    #define XM_PIDIV2 1.5707963267948966f
#endif

inline Vector4 XMLoadFloat4(const Vector4* v)              { return *v; }
inline void    XMStoreFloat4(Vector4* d, Vector4 v)        { *d = v; }
inline Vector4 XMVectorSet(float x,float y,float z,float w){ return {x,y,z,w}; }

inline Vector4 XMQuaternionNormalize(Vector4 q) {
    float len = sqrtf(q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w);
    if (len > 1e-6f) { float inv=1.f/len; return {q.x*inv,q.y*inv,q.z*inv,q.w*inv}; }
    return {0.f,0.f,0.f,1.f};
}
inline Vector4 XMQuaternionSlerp(Vector4 q0, Vector4 q1, float t) {
    float d = q0.x*q1.x + q0.y*q1.y + q0.z*q1.z + q0.w*q1.w;
    if (d < 0.f) { q1.x=-q1.x; q1.y=-q1.y; q1.z=-q1.z; q1.w=-q1.w; d=-d; }
    Vector4 r;
    if (d > 0.9995f) {
        r = {q0.x+t*(q1.x-q0.x), q0.y+t*(q1.y-q0.y), q0.z+t*(q1.z-q0.z), q0.w+t*(q1.w-q0.w)};
    } else {
        float theta0 = acosf(d), theta = theta0*t;
        // sin(theta0) = sqrt(1 - d^2) exactly, so no second sinf/acos-derived call; sin(theta) is evaluated once
        // (d <= 0.9995 here, so the root is >= 0.03 and the division is safe).
        const float invSin0 = 1.0f / sqrtf(1.0f - d*d);
        const float sinT = sinf(theta);
        float s1 = sinT*invSin0;
        float s0 = cosf(theta) - d*s1;
        r = {s0*q0.x+s1*q1.x, s0*q0.y+s1*q1.y, s0*q0.z+s1*q1.z, s0*q0.w+s1*q1.w};
    }
    return XMQuaternionNormalize(r);
}

inline Matrix4x4 XMMatrixIdentity() { return Matrix4x4(); }
inline Matrix4x4 XMMatrixScaling(float x,float y,float z) {
    Matrix4x4 m; m.m[0][0]=x; m.m[1][1]=y; m.m[2][2]=z; return m;
}
inline Matrix4x4 XMMatrixScalingFromVector(Vector4 v) { return XMMatrixScaling(v.x,v.y,v.z); }
inline Matrix4x4 XMMatrixTranslation(float x,float y,float z) {
    Matrix4x4 m; m.m[3][0]=x; m.m[3][1]=y; m.m[3][2]=z; return m;
}
inline Matrix4x4 XMMatrixTranslationFromVector(Vector4 v) { return XMMatrixTranslation(v.x,v.y,v.z); }
inline Matrix4x4 XMMatrixRotationQuaternion(Vector4 q) {
    float x=q.x,y=q.y,z=q.z,w=q.w;
    Matrix4x4 m;
    m.m[0][0]=1-2*(y*y+z*z); m.m[0][1]=2*(x*y+z*w);   m.m[0][2]=2*(x*z-y*w);   m.m[0][3]=0;
    m.m[1][0]=2*(x*y-z*w);   m.m[1][1]=1-2*(x*x+z*z); m.m[1][2]=2*(y*z+x*w);   m.m[1][3]=0;
    m.m[2][0]=2*(x*z+y*w);   m.m[2][1]=2*(y*z-x*w);   m.m[2][2]=1-2*(x*x+y*y); m.m[2][3]=0;
    m.m[3][0]=0;              m.m[3][1]=0;              m.m[3][2]=0;              m.m[3][3]=1;
    return m;
}
inline Matrix4x4 operator*(const Matrix4x4& a, const Matrix4x4& b) {
    Matrix4x4 r; for(int i=0;i<4;i++) { for(int j=0;j<4;j++) { r.m[i][j]=0; for(int k=0;k<4;k++) r.m[i][j]+=a.m[i][k]*b.m[k][j]; } } return r;
}
inline void XMStoreFloat4x4(XMFLOAT4X4* d, const Matrix4x4& s) {
    for(int i=0;i<4;i++) for(int j=0;j<4;j++) d->m[i][j]=s.m[i][j];
}
#endif // !__USE_DIRECTX_11__ && !__USE_DIRECTX_12__ && !(VULKAN && PLATFORM_WINDOWS)

// External references
extern Debug debug;
extern ExceptionHandler exceptionHandler;

//==============================================================================
// Constructor - Initialize the animator with default values
//==============================================================================
GLTFAnimator::GLTFAnimator() : m_isInitialized(false)
{
    // Clear all animation data
    m_animations.clear();
    m_animationInstances.clear();
    
    #if defined(_DEBUG_GLTFANIMATOR_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Constructor called - Animator initialized.");
    #endif
}

//==============================================================================
// Destructor - Clean up all animation resources
//==============================================================================
GLTFAnimator::~GLTFAnimator()
{
    // Clear all animation data to prevent memory leaks
    ClearAllAnimations();
    
    #if defined(_DEBUG_GLTFANIMATOR_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Destructor called - All animations cleared.");
    #endif
}

//==============================================================================
// ParseAnimationsFromGLTF - Main function to parse all animations from GLTF/GLB
//==============================================================================
bool GLTFAnimator::ParseAnimationsFromGLTF(const json& doc, const std::vector<uint8_t>& binaryData)
{
    try
    {
        // Check if animations array exists in the GLTF document
        if (!doc.contains("animations") || !doc["animations"].is_array())
        {
            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] No animations found in GLTF document.");
            #endif
            return true; // Not an error - file simply has no animations
        }

        const auto& animations = doc["animations"];
        
        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Found %d animations in GLTF document.", static_cast<int>(animations.size()));
        #endif

        // Clear any existing animations before loading new ones
        m_animations.clear();
        m_animations.reserve(animations.size());

        // Parse each animation in the document
        for (size_t i = 0; i < animations.size(); ++i)
        {
            const auto& animationJson = animations[i];
            GLTFAnimation animation;

            // Set animation name if provided, otherwise use default
            if (animationJson.contains("name") && animationJson["name"].is_string())
            {
                std::string nameStr = animationJson["name"].get<std::string>();
                animation.name = std::wstring(nameStr.begin(), nameStr.end());
            }
            else
            {
                animation.name = L"Animation_" + std::to_wstring(i);
            }

            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parsing animation: %ls", animation.name.c_str());
            #endif

            // Parse samplers for this animation
            if (!ParseAnimationSamplers(animationJson, doc, binaryData, animation))
            {
                LogAnimationError(L"Failed to parse samplers for animation: " + animation.name);
                continue; // Skip this animation but continue with others
            }

            // Parse channels for this animation
            if (!ParseAnimationChannels(animationJson, doc, animation))
            {
                LogAnimationError(L"Failed to parse channels for animation: " + animation.name);
                continue; // Skip this animation but continue with others
            }

            // Calculate animation duration from all samplers
            animation.duration = 0.0f;
            for (const auto& sampler : animation.samplers)
            {
                animation.duration = std::max(animation.duration, sampler.maxTime);
            }

            // Validate the parsed animation data
            if (!ValidateAnimationData(animation))
            {
                LogAnimationError(L"Animation validation failed for: " + animation.name);
                continue; // Skip invalid animation
            }

            // Add successfully parsed animation to our collection
            m_animations.push_back(std::move(animation));

            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Successfully parsed animation: %ls (Duration: %.2f seconds)", 
                                    animation.name.c_str(), animation.duration);
            #endif
        }

        m_isInitialized = true;

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Animation parsing completed. Total animations loaded: %d", 
                                static_cast<int>(m_animations.size()));
        #endif

        return true;
    }
    catch (const std::exception& ex)
    {
        // Use exception handler for proper error logging
        exceptionHandler.LogException(ex, "GLTFAnimator::ParseAnimationsFromGLTF");
        return false;
    }
}

//==============================================================================
// ParseAnimationSamplers - Parse all samplers for a single animation
// ENHANCED: Now includes Blender GLB/GLTF specific quaternion handling to prevent flipping
//==============================================================================
bool GLTFAnimator::ParseAnimationSamplers(const json& animation, const json& doc, const std::vector<uint8_t>& binaryData, GLTFAnimation& outAnimation)
{
    try
    {
        // Check if samplers array exists
        if (!animation.contains("samplers") || !animation["samplers"].is_array())
        {
            LogAnimationError(L"Animation missing samplers array");
            return false;
        }

        const auto& samplers = animation["samplers"];
        outAnimation.samplers.clear();
        outAnimation.samplers.reserve(samplers.size());

        // ENHANCEMENT: Detect if this is a Blender GLB/GLTF export by checking the document's asset generator
        bool isBlenderExport = false;
        if (doc.contains("asset") && doc["asset"].is_object() && doc["asset"].contains("generator"))
        {
            std::string generator = doc["asset"]["generator"].get<std::string>();
            std::string lowerGen = generator;
            std::transform(lowerGen.begin(), lowerGen.end(), lowerGen.begin(), ::tolower);
            isBlenderExport = (lowerGen.find("blender") != std::string::npos);
            
            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Animation sampler parsing - Blender export detected: %ls", 
                                    isBlenderExport ? L"YES" : L"NO");
            #endif
        }

        // Parse each sampler in the animation
        for (size_t i = 0; i < samplers.size(); ++i)
        {
            const auto& samplerJson = samplers[i];
            AnimationSampler sampler;

            // Parse interpolation method (default to LINEAR if not specified)
            if (samplerJson.contains("interpolation") && samplerJson["interpolation"].is_string())
            {
                std::string interpStr = samplerJson["interpolation"].get<std::string>();
                if (interpStr == "STEP")
                    sampler.interpolation = AnimationInterpolation::STEP;
                else if (interpStr == "CUBICSPLINE")
                    sampler.interpolation = AnimationInterpolation::CUBICSPLINE;
                else
                    sampler.interpolation = AnimationInterpolation::LINEAR;
            }
            else
            {
                sampler.interpolation = AnimationInterpolation::LINEAR;
            }

            // Load input times (keyframe timestamps)
            if (!samplerJson.contains("input") || !samplerJson["input"].is_number_integer())
            {
                LogAnimationError(L"Sampler missing input accessor");
                return false;
            }

            int inputAccessor = samplerJson["input"].get<int>();
            std::vector<float> inputTimes;
            if (!LoadKeyframeData(inputAccessor, doc, binaryData, inputTimes))
            {
                LogAnimationError(L"Failed to load input times for sampler");
                return false;
            }

            // Load output values (keyframe data)
            if (!samplerJson.contains("output") || !samplerJson["output"].is_number_integer())
            {
                LogAnimationError(L"Sampler missing output accessor");
                return false;
            }

            int outputAccessor = samplerJson["output"].get<int>();
            std::vector<float> outputValues;
            if (!LoadKeyframeData(outputAccessor, doc, binaryData, outputValues))
            {
                LogAnimationError(L"Failed to load output values for sampler");
                return false;
            }

            // Determine number of components per keyframe based on the output accessor
            const auto& accessors = doc["accessors"];
            if (outputAccessor >= 0 && outputAccessor < static_cast<int>(accessors.size()))
            {
                const auto& outputAcc = accessors[outputAccessor];
                std::string type = outputAcc.value("type", "");
                
                int componentCount = 1; // Default for SCALAR
                bool isQuaternionData = false;
                if (type == "VEC3") 
                {
                    componentCount = 3;       // Translation, Scale
                }
                else if (type == "VEC4") 
                {
                    componentCount = 4;       // Rotation (quaternion)
                    isQuaternionData = true;
                    
                    #if defined(_DEBUG_GLTFANIMATOR_)
                        debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Quaternion rotation data detected in sampler %d", 
                                            static_cast<int>(i));
                    #endif
                }
                
                // Create keyframes by combining input times with output values
                sampler.keyframes.clear();
                sampler.keyframes.reserve(inputTimes.size());
                
                for (size_t j = 0; j < inputTimes.size(); ++j)
                {
                    AnimationKeyframe keyframe;
                    keyframe.time = inputTimes[j];
                    
                    // Extract the appropriate number of components for this keyframe
                    size_t startIndex = j * componentCount;
                    if (startIndex + componentCount <= outputValues.size())
                    {
                        keyframe.values.assign(outputValues.begin() + startIndex, 
                                             outputValues.begin() + startIndex + componentCount);
                        
                        // CRITICAL FIX: Apply Blender GLB/GLTF specific quaternion corrections
                        if (isBlenderExport && isQuaternionData && keyframe.values.size() == 4)
                        {
                            // Blender exports quaternions that may need normalization and flipping prevention
                            XMFLOAT4 quaternion(keyframe.values[0], keyframe.values[1], keyframe.values[2], keyframe.values[3]);
                            
                            // Normalize the quaternion to ensure it's mathematically valid
                            XMVECTOR quatVec = XMLoadFloat4(&quaternion);
                            quatVec = XMQuaternionNormalize(quatVec);
                            
                            // CRITICAL: Ensure quaternion is in the positive hemisphere to prevent flipping
                            // This is essential for Blender exports which can have inconsistent quaternion signs
                            XMFLOAT4 normalizedQuat;
                            XMStoreFloat4(&normalizedQuat, quatVec);
                            
                            // If w is negative, negate the entire quaternion to ensure positive w
                            // This prevents the "long path" interpolation that causes flipping
                            if (normalizedQuat.w < 0.0f)
                            {
                                normalizedQuat.x = -normalizedQuat.x;
                                normalizedQuat.y = -normalizedQuat.y;
                                normalizedQuat.z = -normalizedQuat.z;
                                normalizedQuat.w = -normalizedQuat.w;
                                
                                #if defined(_DEBUG_GLTFANIMATOR_)
                                    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] BLENDER FIX: Flipped quaternion sign for keyframe %d in sampler %d", 
                                                        static_cast<int>(j), static_cast<int>(i));
                                #endif
                            }
                            
                            // Store the corrected quaternion values back into the keyframe
                            keyframe.values[0] = normalizedQuat.x;
                            keyframe.values[1] = normalizedQuat.y;
                            keyframe.values[2] = normalizedQuat.z;
                            keyframe.values[3] = normalizedQuat.w;
                            
                            #if defined(_DEBUG_GLTFANIMATOR_)
                                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] BLENDER FIX: Normalized quaternion (%.3f, %.3f, %.3f, %.3f)", 
                                                    normalizedQuat.x, normalizedQuat.y, normalizedQuat.z, normalizedQuat.w);
                            #endif
                        }
                    }
                    
                    sampler.keyframes.push_back(keyframe);
                }

                // Calculate min and max times for this sampler
                if (!sampler.keyframes.empty())
                {
                    sampler.minTime = sampler.keyframes.front().time;
                    sampler.maxTime = sampler.keyframes.back().time;
                }

                #if defined(_DEBUG_GLTFANIMATOR_)
                    debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Parsed sampler %d: %d keyframes, %.2f-%.2f seconds%ls", 
                                        static_cast<int>(i), static_cast<int>(sampler.keyframes.size()), sampler.minTime, sampler.maxTime,
                                        (isBlenderExport && isQuaternionData) ? L" [BLENDER QUATERNION CORRECTED]" : L"");
                #endif
            }

            outAnimation.samplers.push_back(std::move(sampler));
        }

        return true;
    }
    catch (const std::exception& ex)
    {
        exceptionHandler.LogException(ex, "GLTFAnimator::ParseAnimationSamplers");
        return false;
    }
}

//==============================================================================
// ParseAnimationChannels - Parse all channels for a single animation
//==============================================================================
bool GLTFAnimator::ParseAnimationChannels(const json& animation, const json& doc, GLTFAnimation& outAnimation)
{
    try
    {
        // Check if channels array exists
        if (!animation.contains("channels") || !animation["channels"].is_array())
        {
            LogAnimationError(L"Animation missing channels array");
            return false;
        }

        const auto& channels = animation["channels"];
        outAnimation.channels.clear();
        outAnimation.channels.reserve(channels.size());

        // Parse each channel in the animation
        for (size_t i = 0; i < channels.size(); ++i)
        {
            const auto& channelJson = channels[i];
            AnimationChannel channel;

            // Parse sampler index
            if (!channelJson.contains("sampler") || !channelJson["sampler"].is_number_integer())
            {
                LogAnimationError(L"Channel missing sampler index");
                continue; // Skip this channel but continue with others
            }
            channel.samplerIndex = channelJson["sampler"].get<int>();

            // Validate sampler index
            if (channel.samplerIndex < 0 || channel.samplerIndex >= static_cast<int>(outAnimation.samplers.size()))
            {
                LogAnimationError(L"Channel has invalid sampler index: " + std::to_wstring(channel.samplerIndex));
                continue; // Skip this channel but continue with others
            }

            // Parse target information
            if (!channelJson.contains("target") || !channelJson["target"].is_object())
            {
                LogAnimationError(L"Channel missing target object");
                continue; // Skip this channel but continue with others
            }

            const auto& target = channelJson["target"];

            // Parse target node index
            if (!target.contains("node") || !target["node"].is_number_integer())
            {
                LogAnimationError(L"Channel target missing node index");
                continue; // Skip this channel but continue with others
            }
            channel.targetNodeIndex = target["node"].get<int>();

            // Parse target path (which property to animate)
            if (!target.contains("path") || !target["path"].is_string())
            {
                LogAnimationError(L"Channel target missing path");
                continue; // Skip this channel but continue with others
            }

            std::string pathStr = target["path"].get<std::string>();
            if (pathStr == "translation")
                channel.targetPath = AnimationTargetPath::TRANSLATION;
            else if (pathStr == "rotation")
                channel.targetPath = AnimationTargetPath::ROTATION;
            else if (pathStr == "scale")
                channel.targetPath = AnimationTargetPath::SCALE;
            else if (pathStr == "weights")
                channel.targetPath = AnimationTargetPath::WEIGHTS;
            else
            {
                LogAnimationWarning(L"Unknown animation target path: " + std::wstring(pathStr.begin(), pathStr.end()));
                continue; // Skip unknown target paths
            }

            outAnimation.channels.push_back(channel);

            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Parsed channel %d: Node %d, Path %d, Sampler %d", 
                                    static_cast<int>(i), channel.targetNodeIndex, static_cast<int>(channel.targetPath), channel.samplerIndex);
            #endif
        }

        return true;
    }
    catch (const std::exception& ex)
    {
        exceptionHandler.LogException(ex, "GLTFAnimator::ParseAnimationChannels");
        return false;
    }
}

//==============================================================================
// LoadKeyframeData - FIXED to handle incorrect accessor count for animation data
//==============================================================================
bool GLTFAnimator::LoadKeyframeData(int accessorIndex, const json& doc, const std::vector<uint8_t>& binaryData, std::vector<float>& outData)
{
    try
    {
        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] LoadKeyframeData called for accessor %d", accessorIndex);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Binary data size: %d bytes", static_cast<int>(binaryData.size()));
        #endif

        // Check if accessors array exists
        if (!doc.contains("accessors") || !doc["accessors"].is_array())
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Document missing accessors array");
            return false;
        }

        const auto& accessors = doc["accessors"];
        
        if (accessorIndex < 0 || accessorIndex >= static_cast<int>(accessors.size()))
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Accessor index %d out of bounds (max: %d)", 
                                accessorIndex, static_cast<int>(accessors.size()) - 1);
            return false;
        }

        const auto& accessor = accessors[accessorIndex];

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Accessor %d details:", accessorIndex);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   Count: %d", accessor.value("count", 0));
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   Type: %hs", accessor.value("type", "UNKNOWN").c_str());
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   ComponentType: %d", accessor.value("componentType", 0));
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   BufferView: %d", accessor.value("bufferView", -1));
        #endif

        // Get buffer view information
        if (!accessor.contains("bufferView") || !accessor["bufferView"].is_number_integer())
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Accessor %d missing bufferView", accessorIndex);
            return false;
        }

        int bufferViewIndex = accessor["bufferView"].get<int>();
        
        if (!doc.contains("bufferViews") || !doc["bufferViews"].is_array())
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Document missing bufferViews array");
            return false;
        }
        
        const auto& bufferViews = doc["bufferViews"];
        
        if (bufferViewIndex < 0 || bufferViewIndex >= static_cast<int>(bufferViews.size()))
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Invalid bufferView index: %d", bufferViewIndex);
            return false;
        }

        const auto& bufferView = bufferViews[bufferViewIndex];

        // Get offset and length information
        int accessorByteOffset = accessor.value("byteOffset", 0);
        int bufferViewByteOffset = bufferView.value("byteOffset", 0);
        int totalByteOffset = accessorByteOffset + bufferViewByteOffset;
        int accessorCount = accessor.value("count", 0);
        int componentType = accessor.value("componentType", 0);
        
        // CRITICAL FIX: Get the ACTUAL data size from bufferView instead of trusting accessor count
        int bufferViewByteLength = bufferView.value("byteLength", 0);
        std::string accessorType = accessor.value("type", "SCALAR");
        
        // Calculate components per element
        int componentsPerElement = 1; // SCALAR
        if (accessorType == "VEC2") componentsPerElement = 2;
        else if (accessorType == "VEC3") componentsPerElement = 3;
        else if (accessorType == "VEC4") componentsPerElement = 4;
        
        // Calculate the REAL count based on buffer size
        int actualFloatCount = bufferViewByteLength / sizeof(float);
        
        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] CRITICAL COUNT FIX:");
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   Accessor count: %d", accessorCount);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   BufferView byteLength: %d", bufferViewByteLength);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   Components per element: %d", componentsPerElement);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   Calculated actual float count: %d", actualFloatCount);
        #endif

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Offset calculation:");
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   Accessor byteOffset: %d", accessorByteOffset);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   BufferView byteOffset: %d", bufferViewByteOffset);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   Total byteOffset: %d", totalByteOffset);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   Using count: %d", actualFloatCount);
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator]   ComponentType: %d", componentType);
        #endif

        // Validate binary data bounds
        if (totalByteOffset < 0 || totalByteOffset >= static_cast<int>(binaryData.size()))
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Invalid byte offset: %d", totalByteOffset);
            return false;
        }

        // Only support FLOAT component type (5126) for animations
        if (componentType != 5126) // GL_FLOAT
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Unsupported component type: %d", componentType);
            return false;
        }

        // Calculate total bytes needed using ACTUAL count
        size_t totalBytes = actualFloatCount * sizeof(float);

        // Validate sufficient data
        if (totalByteOffset + totalBytes > binaryData.size())
        {
            debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Not enough binary data for accessor %d", accessorIndex);
            return false;
        }

        // Copy the float data using ACTUAL count
        outData.clear();
        outData.resize(actualFloatCount);
        
        const float* sourceData = reinterpret_cast<const float*>(binaryData.data() + totalByteOffset);
        std::copy(sourceData, sourceData + actualFloatCount, outData.begin());

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Successfully loaded %d float values from accessor %d (fixed from %d)", 
                                actualFloatCount, accessorIndex, accessorCount);
            
            if (actualFloatCount > 0 && actualFloatCount <= 10) // Print first few values for small arrays
            {
                std::wstring values = L"Values: ";
                for (int i = 0; i < actualFloatCount; ++i)
                {
                    values += std::to_wstring(outData[i]);
                    if (i < actualFloatCount - 1) values += L", ";
                }
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] %ls", values.c_str());
            }
        #endif

        return true;
    }
    catch (const std::exception& ex)
    {
        debug.logDiagMessage(LogLevel::LOG_CRITICAL, L"[GLTFAnimator] Exception in LoadKeyframeData: %hs", ex.what());
        exceptionHandler.LogException(ex, "GLTFAnimator::LoadKeyframeData");
        return false;
    }
}

//==============================================================================
// CreateAnimationInstance - Create a new animation instance for playback
//==============================================================================
bool GLTFAnimator::CreateAnimationInstance(int animationIndex, int parentModelID)
{
    try
    {
        // Validate animation index
        if (animationIndex < 0 || animationIndex >= static_cast<int>(m_animations.size()))
        {
            LogAnimationError(L"Invalid animation index: " + std::to_wstring(animationIndex));
            return false;
        }

        // Check if an instance already exists for this parent model ID
        for (auto& instance : m_animationInstances)
        {
            if (instance.parentModelID == parentModelID)
            {
                // Update existing instance
                instance.animationIndex = animationIndex;
                instance.currentTime = 0.0f;
                instance.isPlaying = false;
                
                #if defined(_DEBUG_GLTFANIMATOR_)
                    debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Updated existing animation instance for parent ID %d", parentModelID);
                #endif
                return true;
            }
        }

        // Create new animation instance
        AnimationInstance instance;
        instance.animationIndex = animationIndex;
        instance.parentModelID = parentModelID;
        instance.currentTime = 0.0f;
        instance.playbackSpeed = 1.0f;
        instance.isPlaying = false;
        instance.isLooping = true;

        m_animationInstances.push_back(instance);

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Created new animation instance for parent ID %d, animation %d", 
                                parentModelID, animationIndex);
        #endif

        return true;
    }
    catch (const std::exception& ex)
    {
        exceptionHandler.LogException(ex, "GLTFAnimator::CreateAnimationInstance");
        return false;
    }
}

//==============================================================================
// StartAnimation - Start playing animation for a specific parent model ID
//==============================================================================
bool GLTFAnimator::StartAnimation(int parentModelID, int animationIndex)
{
    try
    {
        // Validate animation index
        if (animationIndex < 0 || animationIndex >= static_cast<int>(m_animations.size()))
        {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] Invalid animation index %d", animationIndex);
            return false;
        }

        // Find or create animation instance for this parent model ID
        AnimationInstance* instance = GetAnimationInstance(parentModelID);
        if (!instance)
        {
            // Create new animation instance
            AnimationInstance newInstance;
            newInstance.parentModelID = parentModelID;
            newInstance.animationIndex = animationIndex;
            newInstance.isPlaying = true;
            newInstance.isLooping = true;
            newInstance.playbackSpeed = 1.0f;
            
            // CRITICAL FIX: Set currentTime to the ACTUAL animation start time, not 0.0
            const GLTFAnimation& animation = m_animations[animationIndex];
            float animationStartTime = FLT_MAX;
            
            // Find the actual start time from all samplers
            for (const auto& sampler : animation.samplers)
            {
                if (!sampler.keyframes.empty())
                {
                    animationStartTime = std::min(animationStartTime, sampler.keyframes.front().time);
                }
            }
            
            // Use 0.0 as fallback if no keyframes found
            if (animationStartTime == FLT_MAX)
            {
                animationStartTime = 0.0f;
            }
            
            newInstance.currentTime = animationStartTime;
            
            m_animationInstances.push_back(newInstance);

            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Created and started animation %d for parent ID %d (start time: %.6f)", 
                                    animationIndex, parentModelID, animationStartTime);
            #endif
            return true;
        }
        else
        {
            // Update existing instance
            instance->animationIndex = animationIndex;
            instance->isPlaying = true;
            
            // CRITICAL FIX: Reset to actual animation start time
            const GLTFAnimation& animation = m_animations[animationIndex];
            float animationStartTime = FLT_MAX;
            
            // Find the actual start time from all samplers
            for (const auto& sampler : animation.samplers)
            {
                if (!sampler.keyframes.empty())
                {
                    animationStartTime = std::min(animationStartTime, sampler.keyframes.front().time);
                }
            }
            
            // Use 0.0 as fallback if no keyframes found
            if (animationStartTime == FLT_MAX)
            {
                animationStartTime = 0.0f;
            }
            
            instance->currentTime = animationStartTime;

            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Started animation %d for parent ID %d (start time: %.6f)", 
                                    animationIndex, parentModelID, animationStartTime);
            #endif
            return true;
        }
    }
    catch (const std::exception& ex)
    {
        exceptionHandler.LogException(ex, "GLTFAnimator::StartAnimation");
        return false;
    }
}

//==============================================================================
// StopAnimation - Stop playing animation for a specific parent model ID
//==============================================================================
bool GLTFAnimator::StopAnimation(int parentModelID)
{
    AnimationInstance* instance = GetAnimationInstance(parentModelID);
    if (instance)
    {
        instance->isPlaying = false;
        instance->currentTime = 0.0f;

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Stopped animation for parent ID %d", parentModelID);
        #endif
        return true;
    }

    return false;
}

//==============================================================================
// PauseAnimation - Pause animation playback for a specific parent model ID
//==============================================================================
bool GLTFAnimator::PauseAnimation(int parentModelID)
{
    AnimationInstance* instance = GetAnimationInstance(parentModelID);
    if (instance)
    {
        instance->isPlaying = false;

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Paused animation for parent ID %d", parentModelID);
        #endif
        return true;
    }

    return false;
}

//==============================================================================
// ResumeAnimation - Resume animation playback for a specific parent model ID
//==============================================================================
bool GLTFAnimator::ResumeAnimation(int parentModelID)
{
    AnimationInstance* instance = GetAnimationInstance(parentModelID);
    if (instance)
    {
        instance->isPlaying = true;

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Resumed animation for parent ID %d", parentModelID);
        #endif
        return true;
    }

    return false;
}

//==============================================================================
// UpdateAnimations - FIXED to prevent animation jerking on loop
//==============================================================================
void GLTFAnimator::UpdateAnimations(float deltaTime, Model* sceneModels, int maxModels)
{
    try
    {
        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] UpdateAnimations called with deltaTime: %.6f", deltaTime);
        #endif

        // Helper: Determine if a model instance belongs to the given root parent hierarchy.
        // This uses the scene model instance indices as IDs, and walks iParentModelID.
        auto IsInHierarchy = [&](int modelIndex, int rootParentID) -> bool
        {
            // Safety checks
            if (modelIndex < 0 || modelIndex >= maxModels)
                return false;

            // Root must be valid
            if (rootParentID < 0 || rootParentID >= maxModels)
                return false;

            // Walk up the parent chain until we either reach the root or hit a sentinel.
            int current = modelIndex;
            while (current >= 0 && current < maxModels)
            {
                if (current == rootParentID)
                    return true;

                int parent = sceneModels[current].m_modelInfo.iParentModelID;
                if (parent < 0)
                    break;

                current = parent;
            }

            return false;
        };

        // Helper: Reset animated local TRS values to the captured base local TRS.
        auto ResetLocalTRSToBase = [&](int rootParentID)
        {
            for (int i = 0; i < maxModels; ++i)
            {
                if (!sceneModels[i].m_isLoaded)
                    continue;

                if (!IsInHierarchy(i, rootParentID))
                    continue;

                if (!sceneModels[i].m_modelInfo.bHasBaseLocalTRS)
                    continue;

                sceneModels[i].m_modelInfo.animLocalTranslation = sceneModels[i].m_modelInfo.baseLocalTranslation;
                sceneModels[i].m_modelInfo.animLocalRotationQuat = sceneModels[i].m_modelInfo.baseLocalRotationQuat;
                sceneModels[i].m_modelInfo.animLocalScale = sceneModels[i].m_modelInfo.baseLocalScale;
            }
        };

        // Helper: Recompose world matrices from local TRS using parent-child hierarchy.
        auto RecomposeWorldFromLocalTRS = [&](int rootParentID)
        {
            // NOTE: This assumes parents are created before children, which is true for our recursive scene parsing.
            for (int i = 0; i < maxModels; ++i)
            {
                if (!sceneModels[i].m_isLoaded)
                    continue;

                if (!IsInHierarchy(i, rootParentID))
                    continue;

                // Build the LOCAL matrix from animated TRS.
                const XMFLOAT3& t = sceneModels[i].m_modelInfo.animLocalTranslation;
                const XMFLOAT4& q = sceneModels[i].m_modelInfo.animLocalRotationQuat;
                const XMFLOAT3& s = sceneModels[i].m_modelInfo.animLocalScale;

                XMVECTOR tV = XMVectorSet(t.x, t.y, t.z, 1.0f);
                XMVECTOR qV = XMQuaternionNormalize(XMLoadFloat4(&q));
                XMVECTOR sV = XMVectorSet(s.x, s.y, s.z, 0.0f);

                XMMATRIX localM = XMMatrixScalingFromVector(sV) * XMMatrixRotationQuaternion(qV) * XMMatrixTranslationFromVector(tV);

                // Compose WORLD = PARENT_WORLD * LOCAL (or LOCAL if no parent).
                int parentID = sceneModels[i].m_modelInfo.iParentModelID;
                if (parentID >= 0 && parentID < maxModels && sceneModels[parentID].m_isLoaded)
                {
                    sceneModels[i].m_modelInfo.worldMatrix = sceneModels[parentID].m_modelInfo.worldMatrix * localM;
                }
                else
                {
                    sceneModels[i].m_modelInfo.worldMatrix = localM;
                }

                // Update convenience world position (translation) from worldMatrix.
                XMFLOAT4X4 w;
                XMStoreFloat4x4(&w, sceneModels[i].m_modelInfo.worldMatrix);
                sceneModels[i].m_modelInfo.position = XMFLOAT3(w._41, w._42, w._43);
            }
        };

        // Update each active animation instance
        for (auto& instance : m_animationInstances)
        {
            // Skip if animation is not playing
            if (!instance.isPlaying)
                continue;

            // Validate animation index
            if (instance.animationIndex < 0 || instance.animationIndex >= static_cast<int>(m_animations.size()))
            {
                debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] Invalid animation index %d for parent ID %d", instance.animationIndex, instance.parentModelID);
                continue;
            }

            const GLTFAnimation& animation = m_animations[instance.animationIndex];

            // Reset all local TRS values back to base before applying channels.
            // This prevents drift and ensures animations evaluate as absolute LOCAL transforms.
            ResetLocalTRSToBase(instance.parentModelID);

            // Validate animation has non-zero duration
            if (animation.duration <= 0.0f)
            {
                debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] Animation has zero duration %.3f for parent ID %d", animation.duration, instance.parentModelID);
                continue;
            }

            // CRITICAL FIX: Calculate the ACTUAL animation time range from samplers
            float animationStartTime = FLT_MAX;
            float animationEndTime = 0.0f;
            
            // Find the actual start and end times from all samplers
            for (const auto& sampler : animation.samplers)
            {
                if (!sampler.keyframes.empty())
                {
                    animationStartTime = std::min(animationStartTime, sampler.keyframes.front().time);
                    animationEndTime = std::max(animationEndTime, sampler.keyframes.back().time);
                }
            }
            
            // Fallback to 0.0 if no keyframes found
            if (animationStartTime == FLT_MAX)
            {
                animationStartTime = 0.0f;
            }

            // Store previous time for debugging
            float previousTime = instance.currentTime;

            // Determine effective delta: REVERSE negates it; BOUNCE uses bounceGoingForward flag;
            // FORWARD and NONE use the raw positive delta.
            float effectiveDelta = deltaTime * std::abs(instance.playbackSpeed);
            if (instance.direction == AnimationDirection::REVERSE)
            {
                effectiveDelta = -effectiveDelta;
            }
            else if (instance.direction == AnimationDirection::BOUNCE)
            {
                // Negate when we are in the reverse phase of the bounce
                if (!instance.bounceGoingForward)
                    effectiveDelta = -effectiveDelta;
            }
            else
            {
                // FORWARD / NONE: apply playbackSpeed sign directly so negative speed still works
                effectiveDelta = deltaTime * instance.playbackSpeed;
            }

            instance.currentTime += effectiveDelta;

            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Parent ID %d: Time %.6f -> %.6f (Range: %.6f to %.6f, Dir: %d)",
                                    instance.parentModelID, previousTime, instance.currentTime, animationStartTime, animationEndTime,
                                    static_cast<int>(instance.direction));
            #endif

            // Handle animation bounds: looping, stopping, and bounce direction flips
            bool animationJustCompleted = false;

            if (instance.currentTime >= animationEndTime)
            {
                animationJustCompleted = true;

                if (instance.direction == AnimationDirection::BOUNCE)
                {
                    // Reached the end while going forward -- flip to reverse phase
                    instance.currentTime = animationEndTime;
                    instance.bounceGoingForward = false;

                    #if defined(_DEBUG_GLTFANIMATOR_)
                        debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parent ID %d: BOUNCE hit end -- switching to reverse", instance.parentModelID);
                    #endif
                }
                else if (instance.isLooping)
                {
                    #if defined(_DEBUG_GLTFANIMATOR_)
                        debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parent ID %d: Animation completed, LOOPING from %.6f to %.6f",
                                            instance.parentModelID, instance.currentTime, animationStartTime);
                    #endif

                    // PERFECT LOOP RESET: Reset to the ACTUAL start time to prevent jerking
                    float overTime = instance.currentTime - animationEndTime;
                    instance.currentTime = animationStartTime;

                    // Apply overflow time for seamless looping (only if significant)
                    if (overTime > 0.0001f && overTime < (animationEndTime - animationStartTime))
                    {
                        instance.currentTime = animationStartTime + overTime;
                    }

                    #if defined(_DEBUG_GLTFANIMATOR_)
                        debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parent ID %d: Loop reset complete, new time: %.6f",
                                            instance.parentModelID, instance.currentTime);
                    #endif
                }
                else
                {
                    // Non-looping forward: stop at end
                    instance.currentTime = animationEndTime;
                    instance.isPlaying = false;

                    #if defined(_DEBUG_GLTFANIMATOR_)
                        debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parent ID %d: Animation completed and stopped", instance.parentModelID);
                    #endif
                }
            }
            else if (instance.currentTime < animationStartTime)
            {
                if (instance.direction == AnimationDirection::BOUNCE)
                {
                    // Reached the start while going reverse -- flip to forward phase
                    instance.currentTime = animationStartTime;
                    instance.bounceGoingForward = true;

                    if (!instance.isLooping)
                    {
                        // One full bounce cycle complete (forward + reverse) -- stop
                        instance.isPlaying = false;

                        #if defined(_DEBUG_GLTFANIMATOR_)
                            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parent ID %d: BOUNCE cycle complete, stopped (not looping)", instance.parentModelID);
                        #endif
                    }
                    else
                    {
                        #if defined(_DEBUG_GLTFANIMATOR_)
                            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parent ID %d: BOUNCE hit start -- switching to forward", instance.parentModelID);
                        #endif
                    }
                }
                else if (instance.isLooping)
                {
                    // Reverse loop: wrap back to end
                    #if defined(_DEBUG_GLTFANIMATOR_)
                        debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parent ID %d: Reverse loop detected", instance.parentModelID);
                    #endif

                    float underTime = animationStartTime - instance.currentTime;
                    instance.currentTime = animationEndTime - underTime;

                    // Ensure valid bounds after reverse calculation
                    if (instance.currentTime <= animationStartTime || instance.currentTime >= animationEndTime)
                    {
                        instance.currentTime = animationEndTime - 0.001f;
                    }
                }
                else
                {
                    // Non-looping reverse: stop at start
                    instance.currentTime = animationStartTime;
                    instance.isPlaying = false;
                }
            }

            // FINAL SAFETY BOUNDS CHECK: Ensure time is within actual animation bounds
            if (instance.currentTime < animationStartTime)
            {
                instance.currentTime = animationStartTime;
            }
            else if (instance.currentTime > animationEndTime)
            {
                instance.currentTime = animationEndTime;
            }

            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Parent ID %d: Final processed time: %.6f", 
                                    instance.parentModelID, instance.currentTime);
            #endif

            // Apply animation to all channels
            for (const auto& channel : animation.channels)
            {
                // Validate sampler index
                if (channel.samplerIndex < 0 || channel.samplerIndex >= static_cast<int>(animation.samplers.size()))
                {
                    debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] Invalid sampler index %d for parent ID %d", 
                                        channel.samplerIndex, instance.parentModelID);
                    continue;
                }

                const AnimationSampler& sampler = animation.samplers[channel.samplerIndex];

                // Interpolate keyframe values at current time
                std::vector<float> interpolatedValues;
                InterpolateKeyframes(sampler, instance.currentTime, interpolatedValues);

                // Apply the interpolated values to the target node
                ApplyAnimationToNode(channel, interpolatedValues, sceneModels, maxModels, instance.parentModelID);
            }

            // After all channels have been applied (LOCAL TRS), recompose WORLD matrices through the hierarchy.
            RecomposeWorldFromLocalTRS(instance.parentModelID);

            #if defined(_DEBUG_GLTFANIMATOR_)
                // Debug logging for loop detection
                static float debugTimer = 0.0f;
                debugTimer += deltaTime;
                if (debugTimer >= 1.0f || animationJustCompleted) // Log every second or on completion
                {
                    debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Parent ID %d: Animation %d at time %.6f (bounds: %.6f-%.6f, Speed: %.2f, Looping: %s) %s", 
                                        instance.parentModelID, instance.animationIndex, instance.currentTime, 
                                        animationStartTime, animationEndTime, instance.playbackSpeed, 
                                        instance.isLooping ? L"Yes" : L"No",
                                        animationJustCompleted ? L"[JUST LOOPED]" : L"");
                    debugTimer = 0.0f;
                }
            #endif
        }
    }
    catch (const std::exception& ex)
    {
        debug.logDiagMessage(LogLevel::LOG_CRITICAL, L"[GLTFAnimator] Exception in UpdateAnimations: %s", ex.what());
        exceptionHandler.LogException(ex, "GLTFAnimator::UpdateAnimations");
    }
}

//==============================================================================
// InterpolateKeyframes - FIXED with proper quaternion SLERP to prevent flipping
//==============================================================================
void GLTFAnimator::InterpolateKeyframes(const AnimationSampler& sampler, float time, std::vector<float>& outValues)
{
    try
    {
        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] InterpolateKeyframes called with time: %.6f", time);
        #endif

        // Handle empty keyframes - critical safety check
        if (sampler.keyframes.empty())
        {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] Empty keyframes in sampler");
            outValues.clear();
            return;
        }

        // Handle single keyframe - no interpolation needed
        if (sampler.keyframes.size() == 1)
        {
            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Single keyframe, using direct values");
            #endif
            outValues = sampler.keyframes[0].values;
            return;
        }

        // Get actual keyframe time range
        float firstKeyframeTime = sampler.keyframes.front().time;
        float lastKeyframeTime = sampler.keyframes.back().time;

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Keyframe time range: %.6f to %.6f", firstKeyframeTime, lastKeyframeTime);
        #endif

        // Handle time BEFORE first keyframe
        if (time < firstKeyframeTime)
        {
            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Time %.6f is before first keyframe %.6f - using first keyframe values", time, firstKeyframeTime);
            #endif
            outValues = sampler.keyframes[0].values;
            return;
        }

        // Handle time AFTER last keyframe
        if (time > lastKeyframeTime)
        {
            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Time %.6f is after last keyframe %.6f - using last keyframe values", time, lastKeyframeTime);
            #endif
            outValues = sampler.keyframes.back().values;
            return;
        }

        // Find the keyframes to interpolate between
        size_t leftIndex = 0;
        size_t rightIndex = sampler.keyframes.size() - 1;

        // Find the appropriate keyframe pair for interpolation
        bool foundPair = false;
        for (size_t i = 0; i < sampler.keyframes.size() - 1; ++i)
        {
            if (time >= sampler.keyframes[i].time && time <= sampler.keyframes[i + 1].time)
            {
                leftIndex = i;
                rightIndex = i + 1;
                foundPair = true;
                break;
            }
        }

        // If no pair found, handle edge cases
        if (!foundPair)
        {
            if (time <= sampler.keyframes[0].time)
            {
                outValues = sampler.keyframes[0].values;
                return;
            }
            else if (time >= sampler.keyframes.back().time)
            {
                outValues = sampler.keyframes.back().values;
                return;
            }
            else
            {
                // Find closest keyframe as fallback
                float minDist = FLT_MAX;
                size_t closestIndex = 0;
                for (size_t i = 0; i < sampler.keyframes.size(); ++i)
                {
                    float dist = fabsf(time - sampler.keyframes[i].time);
                    if (dist < minDist)
                    {
                        minDist = dist;
                        closestIndex = i;
                    }
                }
                outValues = sampler.keyframes[closestIndex].values;
                return;
            }
        }

        const AnimationKeyframe& leftFrame = sampler.keyframes[leftIndex];
        const AnimationKeyframe& rightFrame = sampler.keyframes[rightIndex];

        // Validate that both keyframes have values
        if (leftFrame.values.empty() || rightFrame.values.empty())
        {
            debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] Empty keyframe values detected");
            outValues.clear();
            return;
        }

        // Use minimum component count for safe interpolation
        size_t componentCount = std::min(leftFrame.values.size(), rightFrame.values.size());

        // Calculate interpolation factor
        float timeDiff = rightFrame.time - leftFrame.time;
        float t = 0.0f;

        if (timeDiff > 0.0001f)
        {
            t = (time - leftFrame.time) / timeDiff;
            t = std::clamp(t, 0.0f, 1.0f);
        }

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Interpolation factor t=%.6f", t);
        #endif

        outValues.clear();
        outValues.resize(componentCount);

        // CRITICAL FIX: Check if this is quaternion data (4 components) and use SLERP
        if (componentCount == 4)
        {
            // This is quaternion rotation data - use SLERP to prevent flipping
            XMFLOAT4 q1(leftFrame.values[0], leftFrame.values[1], leftFrame.values[2], leftFrame.values[3]);
            XMFLOAT4 q2(rightFrame.values[0], rightFrame.values[1], rightFrame.values[2], rightFrame.values[3]);
            
            // CRITICAL: Ensure we take the shortest path by checking dot product
            float dot = q1.x * q2.x + q1.y * q2.y + q1.z * q2.z + q1.w * q2.w;
            
            // If dot product is negative, negate one quaternion to take shortest path
            if (dot < 0.0f)
            {
                q2.x = -q2.x;
                q2.y = -q2.y;
                q2.z = -q2.z;
                q2.w = -q2.w;
                dot = -dot;
            }
            
            // Use SLERP for smooth quaternion interpolation
            XMVECTOR quat1 = XMLoadFloat4(&q1);
            XMVECTOR quat2 = XMLoadFloat4(&q2);
            XMVECTOR result = XMQuaternionSlerp(quat1, quat2, t);
            
            XMFLOAT4 resultFloat;
            XMStoreFloat4(&resultFloat, result);
            
            outValues[0] = resultFloat.x;
            outValues[1] = resultFloat.y;
            outValues[2] = resultFloat.z;
            outValues[3] = resultFloat.w;
            
            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Applied QUATERNION SLERP interpolation (dot=%.3f, t=%.3f)", dot, t);
            #endif
        }
        else
        {
            // Regular LINEAR interpolation for translation, scale, etc.
            for (size_t i = 0; i < componentCount; ++i)
            {
                outValues[i] = leftFrame.values[i] + t * (rightFrame.values[i] - leftFrame.values[i]);
            }
            
            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Applied LINEAR interpolation for %d components", static_cast<int>(componentCount));
            #endif
        }
    }
    catch (const std::exception& ex)
    {
        debug.logDiagMessage(LogLevel::LOG_CRITICAL, L"[GLTFAnimator] Exception in InterpolateKeyframes: %hs", ex.what());
        exceptionHandler.LogException(ex, "GLTFAnimator::InterpolateKeyframes");
        outValues.clear();
    }
}

//==============================================================================
// ForceAnimationReset - Force complete animation state reset (for debugging)
//==============================================================================
void GLTFAnimator::ForceAnimationReset(int parentModelID)
{
    AnimationInstance* instance = GetAnimationInstance(parentModelID);
    if (instance)
    {
        instance->currentTime = 0.0f;
        instance->isPlaying = true;
        
        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] FORCED animation reset for parent ID %d", parentModelID);
        #endif
    }
}

//==============================================================================
// ApplyAnimationToNode - Apply animated values to a specific model node (Enhanced Version)
// This version accumulates all animation channels per model and applies them together
// for more accurate transformation results when multiple channels animate the same node
//==============================================================================
void GLTFAnimator::ApplyAnimationToNode(const AnimationChannel& channel, const std::vector<float>& values, Model* sceneModels, int maxModels, int parentModelID)
{
    try
    {
        // Find all models that belong to this parent model ID (full hierarchy walk).
        for (int i = 0; i < maxModels; ++i)
        {
            // Skip unloaded models
            if (!sceneModels[i].m_isLoaded)
                continue;

            // Walk the parent chain from this model to the root.
            // A model is a target if it IS the root or is a descendant of it.
            bool isTargetModel = false;
            int cur = i;
            while (cur >= 0 && cur < maxModels)
            {
                if (cur == parentModelID)
                {
                    isTargetModel = true;
                    break;
                }
                int pid = sceneModels[cur].m_modelInfo.iParentModelID;
                if (pid < 0) break;
                cur = pid;
            }

            if (!isTargetModel)
                continue;

            // Only apply to the exact GLTF node targeted by this channel.
            // Without this mapping, animations will be incorrectly applied across the entire hierarchy.
            if (sceneModels[i].m_modelInfo.gltfNodeIndex < 0)
                continue;

            if (sceneModels[i].m_modelInfo.gltfNodeIndex != channel.targetNodeIndex)
                continue;

            // Apply animation based on target path.
            // IMPORTANT: GLTF animation channels provide LOCAL TRS values.
            // We write these into animLocal* fields and let UpdateAnimations() recompose world matrices.
            switch (channel.targetPath)
            {
                case AnimationTargetPath::TRANSLATION:
                {
                    if (values.size() >= 3)
                    {
                        // Apply GLTF→DX coordinate conversion (FLIP_Z: negate Z).
                        // Static node transforms do this via ConvertTranslation() in GetNodeWorldMatrix;
                        // animation keyframes must receive the same treatment here.
                        sceneModels[i].m_modelInfo.animLocalTranslation.x =  values[0];
                        sceneModels[i].m_modelInfo.animLocalTranslation.y =  values[1];
                        sceneModels[i].m_modelInfo.animLocalTranslation.z = -values[2];

                        #if defined(_DEBUG_GLTFANIMATOR_)
                            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Applied translation to model %d: (%.2f, %.2f, %.2f)",
                                                i, values[0], values[1], values[2]);
                        #endif
                    }
                    break;
                }

                case AnimationTargetPath::ROTATION:
                {
                    if (values.size() >= 4)
                    {
                        // Apply GLTF→DX coordinate conversion before normalisation.
                        // FLIP_Z negates qx and qy — the same transform ConvertQuat() applies to
                        // static node rotations in GetNodeWorldMatrix(). Without this the animated
                        // quaternion stays in GLTF right-handed space and the whole ship Z-flips.
                        XMFLOAT4 animRotation(-values[0], -values[1], values[2], values[3]);

                        // Normalize the quaternion to ensure it's valid
                        XMVECTOR quatVec = XMLoadFloat4(&animRotation);
                        quatVec = XMQuaternionNormalize(quatVec);
                        XMStoreFloat4(&animRotation, quatVec);

                        // Store the quaternion as the LOCAL animated rotation.
                        sceneModels[i].m_modelInfo.animLocalRotationQuat = animRotation;

                        // Convert quaternion to Euler angles for storage in ModelInfo
                        // This conversion allows compatibility with existing model transformation code

                        // Extract Euler angles from normalized quaternion using standard conversion
                        float x, y, z;

                        // Roll (x-axis rotation)
                        float sinr_cosp = 2.0f * (animRotation.w * animRotation.x + animRotation.y * animRotation.z);
                        float cosr_cosp = 1.0f - 2.0f * (animRotation.x * animRotation.x + animRotation.y * animRotation.y);
                        x = atan2(sinr_cosp, cosr_cosp);

                        // Pitch (y-axis rotation)
                        float sinp = 2.0f * (animRotation.w * animRotation.y - animRotation.z * animRotation.x);
                        if (abs(sinp) >= 1.0f)
                            y = copysign(XM_PI / 2.0f, sinp); // Use 90 degrees if out of range
                        else
                            y = asin(sinp);

                        // Yaw (z-axis rotation)
                        float siny_cosp = 2.0f * (animRotation.w * animRotation.z + animRotation.x * animRotation.y);
                        float cosy_cosp = 1.0f - 2.0f * (animRotation.y * animRotation.y + animRotation.z * animRotation.z);
                        z = atan2(siny_cosp, cosy_cosp);

                        // Store the converted Euler angles for legacy debug/inspection ONLY.
                        // The renderer uses worldMatrix; recomposition is performed in UpdateAnimations().
                        sceneModels[i].m_modelInfo.rotation = XMFLOAT3(x, y, z);

                        #if defined(_DEBUG_GLTFANIMATOR_)
                            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Applied rotation to model %d: Quat(%.2f,%.2f,%.2f,%.2f) -> Euler(%.2f,%.2f,%.2f)",
                                                i, animRotation.x, animRotation.y, animRotation.z, animRotation.w, x, y, z);
                        #endif
                    }
                    break;
                }

                case AnimationTargetPath::SCALE:
                {
                    if (values.size() >= 3)
                    {
                        // Update the model's LOCAL scale with animated scale values
                        sceneModels[i].m_modelInfo.animLocalScale.x = values[0];
                        sceneModels[i].m_modelInfo.animLocalScale.y = values[1];
                        sceneModels[i].m_modelInfo.animLocalScale.z = values[2];

                        #if defined(_DEBUG_GLTFANIMATOR_)
                            debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Applied scale to model %d: (%.2f, %.2f, %.2f)",
                                                i, values[0], values[1], values[2]);
                        #endif
                    }
                    break;
                }

                case AnimationTargetPath::WEIGHTS:
                {
                    // Morph target weights - not implemented in current system
                    // This would require additional model data structures for blend shapes/morph targets
                    LogAnimationWarning(L"Morph target weights animation not implemented in current model system");
                    break;
                }

                default:
                {
                    LogAnimationWarning(L"Unknown animation target path encountered");
                    break;
                }
            }

            // NOTE: worldMatrix recomposition is handled in UpdateAnimations() after all channels are applied.
        }
    }
    catch (const std::exception& ex)
    {
        exceptionHandler.LogException(ex, "GLTFAnimator::ApplyAnimationToNode");
    }
}


//==============================================================================
// SlerpQuaternions - Spherical linear interpolation between two quaternions
//==============================================================================
XMFLOAT4 GLTFAnimator::SlerpQuaternions(const XMFLOAT4& q1, const XMFLOAT4& q2, float t)
{
   try
   {
       XMVECTOR quat1 = XMLoadFloat4(&q1);
       XMVECTOR quat2 = XMLoadFloat4(&q2);
       
       // Perform spherical linear interpolation
       XMVECTOR result = XMQuaternionSlerp(quat1, quat2, t);
       
       XMFLOAT4 output;
       XMStoreFloat4(&output, result);
       return output;
   }
   catch (const std::exception& ex)
   {
       exceptionHandler.LogException(ex, "GLTFAnimator::SlerpQuaternions");
       return q1; // Return first quaternion on error
   }
}

//==============================================================================
// Query and Control Functions
//==============================================================================

int GLTFAnimator::GetAnimationCount() const
{
   return static_cast<int>(m_animations.size());
}

const GLTFAnimation* GLTFAnimator::GetAnimation(int index) const
{
   if (index >= 0 && index < static_cast<int>(m_animations.size()))
   {
       return &m_animations[index];
   }
   return nullptr;
}

AnimationInstance* GLTFAnimator::GetAnimationInstance(int parentModelID)
{
   for (auto& instance : m_animationInstances)
   {
       if (instance.parentModelID == parentModelID)
       {
           return &instance;
       }
   }
   return nullptr;
}

bool GLTFAnimator::SetAnimationSpeed(int parentModelID, float speed)
{
   AnimationInstance* instance = GetAnimationInstance(parentModelID);
   if (instance)
   {
       instance->playbackSpeed = speed;
       return true;
   }
   return false;
}

bool GLTFAnimator::SetAnimationLooping(int parentModelID, bool looping)
{
   AnimationInstance* instance = GetAnimationInstance(parentModelID);
   if (instance)
   {
       instance->isLooping = looping;
       return true;
   }
   return false;
}

bool GLTFAnimator::SetAnimationTime(int parentModelID, float time)
{
   AnimationInstance* instance = GetAnimationInstance(parentModelID);
   if (instance && instance->animationIndex >= 0 && instance->animationIndex < static_cast<int>(m_animations.size()))
   {
       const GLTFAnimation& animation = m_animations[instance->animationIndex];
       instance->currentTime = std::clamp(time, 0.0f, animation.duration);
       return true;
   }
   return false;
}

float GLTFAnimator::GetAnimationTime(int parentModelID) const
{
   for (const auto& instance : m_animationInstances)
   {
       if (instance.parentModelID == parentModelID)
       {
           return instance.currentTime;
       }
   }
   return 0.0f;
}

float GLTFAnimator::GetAnimationDuration(int animationIndex) const
{
   if (animationIndex >= 0 && animationIndex < static_cast<int>(m_animations.size()))
   {
       return m_animations[animationIndex].duration;
   }
   return 0.0f;
}

bool GLTFAnimator::IsAnimationPlaying(int parentModelID) const
{
   for (const auto& instance : m_animationInstances)
   {
       if (instance.parentModelID == parentModelID)
       {
           return instance.isPlaying;
       }
   }
   return false;
}

//==============================================================================
// SetAnimationDirection - Sets the playback direction for an animation instance.
// NONE    (0): No change.
// FORWARD (1): Play forward until end; respects isLooping.
// REVERSE (2): Play backward from current position; respects isLooping.
// BOUNCE  (3): Play forward to end, then reverse to start; repeats if looping.
//==============================================================================
void GLTFAnimator::SetAnimationDirection(int parentModelID, AnimationDirection direction)
{
    // NONE means leave everything unchanged
    if (direction == AnimationDirection::NONE)
        return;

    AnimationInstance* instance = GetAnimationInstance(parentModelID);
    if (!instance)
    {
        debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] SetAnimationDirection: no instance for parent ID %d", parentModelID);
        return;
    }

    instance->direction = direction;

    if (direction == AnimationDirection::BOUNCE)
    {
        // Determine starting phase from the current playback speed sign so that
        // if the caller has already set a negative speed we respect that intent.
        instance->bounceGoingForward = (instance->playbackSpeed >= 0.0f);
    }

    #if defined(_DEBUG_GLTFANIMATOR_)
        debug.logLevelMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] SetAnimationDirection: parent ID %d direction set to %d",
                            parentModelID, static_cast<int>(direction));
    #endif
}

//==============================================================================
// AtAnimationEndFrame - Returns TRUE when the animation is sitting at its last
// keyframe.  On TRUE, frameIndex is set to the index of that last keyframe
// (relative to the first non-empty sampler in the animation).  On FALSE,
// frameIndex is left unchanged.
//==============================================================================
bool GLTFAnimator::AtAnimationEndFrame(int parentModelID, int& frameIndex)
{
    const AnimationInstance* instance = nullptr;
    for (const auto& inst : m_animationInstances)
    {
        if (inst.parentModelID == parentModelID)
        {
            instance = &inst;
            break;
        }
    }

    if (!instance)
        return false;

    if (instance->animationIndex < 0 || instance->animationIndex >= static_cast<int>(m_animations.size()))
        return false;

    const GLTFAnimation& animation = m_animations[instance->animationIndex];

    // Determine the actual end time and last keyframe index from the first non-empty sampler
    for (const auto& sampler : animation.samplers)
    {
        if (sampler.keyframes.empty())
            continue;

        float endTime = sampler.keyframes.back().time;

        if (instance->currentTime >= endTime)
        {
            frameIndex = static_cast<int>(sampler.keyframes.size()) - 1;

            #if defined(_DEBUG_GLTFANIMATOR_)
                debug.logLevelMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] AtAnimationEndFrame: parent ID %d at last frame %d (time %.6f)",
                                    parentModelID, frameIndex, instance->currentTime);
            #endif
            return true;
        }

        // Only need to check the first non-empty sampler; all samplers share the same time axis
        return false;
    }

    return false;
}

//==============================================================================
// HoldAnimationAtFrame - Pauses the animation and holds it at the given
// keyframe index.  frameIndex is clamped to valid keyframe bounds.
// Uses the first non-empty sampler as the keyframe time reference.
//==============================================================================
void GLTFAnimator::HoldAnimationAtFrame(int parentModelID, int frameIndex)
{
    AnimationInstance* instance = GetAnimationInstance(parentModelID);
    if (!instance)
    {
        debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] HoldAnimationAtFrame: no instance for parent ID %d", parentModelID);
        return;
    }

    if (instance->animationIndex < 0 || instance->animationIndex >= static_cast<int>(m_animations.size()))
        return;

    const GLTFAnimation& animation = m_animations[instance->animationIndex];

    // Find the first non-empty sampler to use as the keyframe time reference
    for (const auto& sampler : animation.samplers)
    {
        if (sampler.keyframes.empty())
            continue;

        // Clamp frameIndex to valid keyframe range
        int clampedIndex = std::clamp(frameIndex, 0, static_cast<int>(sampler.keyframes.size()) - 1);
        instance->currentTime = sampler.keyframes[clampedIndex].time;
        instance->isPlaying = false;

        #if defined(_DEBUG_GLTFANIMATOR_)
            debug.logLevelMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] HoldAnimationAtFrame: parent ID %d held at frame %d (time %.6f)",
                                parentModelID, clampedIndex, instance->currentTime);
        #endif
        return;
    }
}

//==============================================================================
// Cleanup and Utility Functions
//==============================================================================

void GLTFAnimator::ClearAllAnimations()
{
   m_animations.clear();
   m_animationInstances.clear();
   m_isInitialized = false;

   #if defined(_DEBUG_GLTFANIMATOR_)
       debug.logLevelMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] All animations cleared.");
   #endif
}

void GLTFAnimator::RemoveAnimationInstance(int parentModelID)
{
   auto it = std::remove_if(m_animationInstances.begin(), m_animationInstances.end(),
       [parentModelID](const AnimationInstance& instance) {
           return instance.parentModelID == parentModelID;
       });
   
   if (it != m_animationInstances.end())
   {
       m_animationInstances.erase(it, m_animationInstances.end());
       
       #if defined(_DEBUG_GLTFANIMATOR_)
           debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Removed animation instance for parent ID %d", parentModelID);
       #endif
   }
}

void GLTFAnimator::DebugPrintAnimationInfo() const
{
   #if defined(_DEBUG_GLTFANIMATOR_)
       debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Total animations loaded: %d", static_cast<int>(m_animations.size()));
       
       for (size_t i = 0; i < m_animations.size(); ++i)
       {
           const GLTFAnimation& anim = m_animations[i];
           debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Animation %d: %ls (Duration: %.2f, Samplers: %d, Channels: %d)", 
                               static_cast<int>(i), anim.name.c_str(), anim.duration, 
                               static_cast<int>(anim.samplers.size()), static_cast<int>(anim.channels.size()));
       }

       debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Active animation instances: %d", static_cast<int>(m_animationInstances.size()));
       
       for (const auto& instance : m_animationInstances)
       {
           debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] Instance: Parent ID %d, Animation %d, Time %.2f, Playing: %s", 
                               instance.parentModelID, instance.animationIndex, instance.currentTime, 
                               instance.isPlaying ? L"Yes" : L"No");
       }
   #endif
}

//==============================================================================
// Validation and Error Handling Functions
//==============================================================================

bool GLTFAnimator::ValidateAnimationData(const GLTFAnimation& animation) const
{
   // Check if animation has valid duration
   if (animation.duration <= 0.0f)
   {
       LogAnimationWarning(L"Animation has zero or negative duration: " + animation.name);
       return false;
   }

   // Check if animation has samplers and channels
   if (animation.samplers.empty())
   {
       LogAnimationWarning(L"Animation has no samplers: " + animation.name);
       return false;
   }

   if (animation.channels.empty())
   {
       LogAnimationWarning(L"Animation has no channels: " + animation.name);
       return false;
   }

   // Validate each channel references a valid sampler
   for (const auto& channel : animation.channels)
   {
       if (channel.samplerIndex < 0 || channel.samplerIndex >= static_cast<int>(animation.samplers.size()))
       {
           LogAnimationWarning(L"Channel references invalid sampler index in animation: " + animation.name);
           return false;
       }
   }

   return true;
}

//==============================================================================
// ValidateAccessorIndex - ENHANCED validation with debug output
//==============================================================================
bool GLTFAnimator::ValidateAccessorIndex(int accessorIndex, const json& doc) const
{
 /*
    #if defined(_DEBUG_GLTFANIMATOR_)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] ValidateAccessorIndex called with index: %d", accessorIndex);
    #endif

    // Check if accessors array exists in the document
    if (!doc.contains("accessors") || !doc["accessors"].is_array())
    {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] GLTF document missing accessors array");
        LogAnimationError(L"GLTF document missing accessors array");
        return false;
    }

    const auto& accessors = doc["accessors"];
    
    #if defined(_DEBUG_GLTFANIMATOR_)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Document has %d accessors, requested index: %d", 
                            static_cast<int>(accessors.size()), accessorIndex);
    #endif

    // CRITICAL DEBUG: If accessor doesn't exist, print full accessor info
    if (accessorIndex < 0 || accessorIndex >= static_cast<int>(accessors.size()))
    {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] ACCESSOR INDEX OUT OF BOUNDS! Requested: %d, Available: 0-%d",
                             accessorIndex, static_cast<int>(accessors.size()) - 1);

        #if defined(_DEBUG_GLTFANIMATOR_)
            // Print all available accessors for debugging
            debug.logDebugMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Available accessors:");
            for (size_t i = 0; i < accessors.size(); ++i)
            {
                const auto& acc = accessors[i];
                int count = acc.value("count", 0);
                std::string type = acc.value("type", "UNKNOWN");
                int componentType = acc.value("componentType", 0);
                int bufferView = acc.value("bufferView", -1);
                
                debug.logDebugMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator]   Accessor %d: count=%d, type=%hs, componentType=%d, bufferView=%d", 
                                    static_cast<int>(i), count, type.c_str(), componentType, bufferView);
            }
        #endif
        
        LogAnimationError(L"Accessor index out of bounds: " + std::to_wstring(accessorIndex));
        return false;
    }

    // Additional validation - check if the accessor has valid data
    const auto& accessor = accessors[accessorIndex];
    if (!accessor.contains("count") || !accessor.contains("componentType"))
    {
        debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] Accessor %d missing required fields (count or componentType)", accessorIndex);
        LogAnimationError(L"Accessor missing required fields: " + std::to_wstring(accessorIndex));
        return false;
    }

    #if defined(_DEBUG_GLTFANIMATOR_)
        debug.logDebugMessage(LogLevel::LOG_DEBUG, L"[GLTFAnimator] Accessor %d validation passed", accessorIndex);
    #endif

*/
    return true;
}

void GLTFAnimator::LogAnimationError(const std::wstring& errorMessage) const
{
   debug.logDiagMessage(LogLevel::LOG_ERROR, L"[GLTFAnimator] ERROR: %ls", errorMessage.c_str());
}

void GLTFAnimator::LogAnimationWarning(const std::wstring& warningMessage) const
{
   debug.logDiagMessage(LogLevel::LOG_WARNING, L"[GLTFAnimator] WARNING: %ls", warningMessage.c_str());
}

void GLTFAnimator::LogAnimationInfo(const std::wstring& infoMessage) const
{
   #if defined(_DEBUG_GLTFANIMATOR_)
       debug.logDebugMessage(LogLevel::LOG_INFO, L"[GLTFAnimator] %ls", infoMessage.c_str());
   #endif
}

//==============================================================================
// CreateTransformMatrix - Creates a transformation matrix from TRS components
// Combines translation, rotation (quaternion), and scale into a single world matrix
// Order: Scale * Rotation * Translation (SRT order for proper transformation)
//==============================================================================
XMMATRIX GLTFAnimator::CreateTransformMatrix(const XMFLOAT3& translation, const XMFLOAT4& rotation, const XMFLOAT3& scale)
{
    try
    {
        // Create scale matrix from scale components
        XMMATRIX scaleMatrix = XMMatrixScaling(scale.x, scale.y, scale.z);
        
        // Create rotation matrix from quaternion
        XMVECTOR rotationQuat = XMLoadFloat4(&rotation);
        
        // Normalize the quaternion to ensure it's a valid rotation
        rotationQuat = XMQuaternionNormalize(rotationQuat);
        
        // Convert quaternion to rotation matrix
        XMMATRIX rotationMatrix = XMMatrixRotationQuaternion(rotationQuat);
        
        // Create translation matrix from translation components
        XMMATRIX translationMatrix = XMMatrixTranslation(translation.x, translation.y, translation.z);
        
        // Combine transformations in the correct order: Scale * Rotation * Translation
        // This order ensures that scaling happens first in local space, then rotation, then translation
        XMMATRIX worldMatrix = scaleMatrix * rotationMatrix * translationMatrix;
        
        #if defined(_DEBUG_GLTFANIMATOR_)
            // Log the transformation components for debugging
            debug.logDebugMessage(LogLevel::LOG_DEBUG, 
                L"[GLTFAnimator] CreateTransformMatrix - T:(%.2f,%.2f,%.2f) R:(%.2f,%.2f,%.2f,%.2f) S:(%.2f,%.2f,%.2f)",
                translation.x, translation.y, translation.z,
                rotation.x, rotation.y, rotation.z, rotation.w,
                scale.x, scale.y, scale.z);
        #endif
        
        return worldMatrix;
    }
    catch (const std::exception& ex)
    {
        // Handle any exceptions that might occur during matrix creation
        exceptionHandler.LogException(ex, "GLTFAnimator::CreateTransformMatrix");
        
        // Return identity matrix as fallback in case of error
        return XMMatrixIdentity();
    }
}

