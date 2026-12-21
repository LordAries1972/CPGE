#pragma once

//-------------------------------------------------------------------------------------------------
// Physics.h - Comprehensive Physics Simulation Class
// 
// Purpose: Provides high-performance physics calculations for gaming platforms including
//          curved paths, reflections, gravity, collisions, ragdoll physics, and more.
//          Optimized for real-time performance with MathPrecalculation integration.
//
// Features:
// - 2D and 3D curved path calculations with up to 1024 coordinates
// - Reflection path calculations based on speed, force, and angle
// - Variable gravity intensity with distance-based calculations
// - Bouncing mechanics with inertia and directional forces
// - Advanced collision detection and response systems
// - Ragdoll physics with joint constraints
// - Newtonian motion simulation
// - Audio physics for sound propagation
// - Particle system physics
// - Physics-based animation blending
//-------------------------------------------------------------------------------------------------

#include "Includes.h"
#include "Debug.h"
#include "ExceptionHandler.h"
#include "MathPrecalculation.h"
#include "ThreadManager.h"

#if defined(__USE_DIRECTX_11__) || defined(__USE_DIRECTX_12__)
    #include <DirectXMath.h>
    using namespace DirectX;
#endif

#include <vector>
#include <array>
#include <unordered_map>
#include <memory>
#include <atomic>
#include <mutex>

#pragma warning(push)
#pragma warning(disable: 4101)

//==============================================================================
// Physics Constants and Configuration
//==============================================================================
const int MAX_PATH_COORDINATES = 1024;                                         // Maximum number of coordinates in a curved path
const int MAX_COLLISION_CONTACTS = 32;                                         // Maximum collision contact points per object
const int MAX_RAGDOLL_JOINTS = 64;                                             // Maximum number of joints in ragdoll system
const int MAX_PARTICLE_COUNT = 10000;                                          // Maximum particles in a system
const int AUDIO_PROPAGATION_SAMPLES = 256;                                     // Audio propagation calculation samples

const float DEFAULT_GRAVITY = 9.81f;                                           // Earth's gravity in m/s�
const float MIN_VELOCITY_THRESHOLD = 0.001f;                                   // Minimum velocity before object stops
const float DEFAULT_AIR_RESISTANCE = 0.01f;                                    // Default air resistance coefficient
const float DEFAULT_RESTITUTION = 0.8f;                                        // Default bounce coefficient
const float DEFAULT_FRICTION = 0.3f;                                           // Default friction coefficient

//==============================================================================
// Physics Data Structures
//==============================================================================

// 2D Vector structure for physics calculations
struct PhysicsVector2D {
    float x, y;

    // Constructor with default values
    PhysicsVector2D(float x = 0.0f, float y = 0.0f) : x(x), y(y) {}

    // Vector operations
    PhysicsVector2D operator+(const PhysicsVector2D& other) const { return PhysicsVector2D(x + other.x, y + other.y); }
    PhysicsVector2D operator-(const PhysicsVector2D& other) const { return PhysicsVector2D(x - other.x, y - other.y); }
    PhysicsVector2D operator*(float scalar) const { return PhysicsVector2D(x * scalar, y * scalar); }
    PhysicsVector2D& operator+=(const PhysicsVector2D& other) { x += other.x; y += other.y; return *this; }
    PhysicsVector2D& operator-=(const PhysicsVector2D& other) { x -= other.x; y -= other.y; return *this; }
    PhysicsVector2D& operator*=(float scalar) { x *= scalar; y *= scalar; return *this; }

    // Utility functions
    float Magnitude() const;
    float MagnitudeSquared() const { return x * x + y * y; }
    PhysicsVector2D Normalized() const;
    float Dot(const PhysicsVector2D& other) const { return x * other.x + y * other.y; }
    float Cross(const PhysicsVector2D& other) const { return x * other.y - y * other.x; }
};

// 3D Vector structure for physics calculations
struct PhysicsVector3D {
    float x, y, z;

    // Constructor with default values
    PhysicsVector3D(float x = 0.0f, float y = 0.0f, float z = 0.0f) : x(x), y(y), z(z) {}

    // Conversion from XMFLOAT3
    PhysicsVector3D(const XMFLOAT3& xmFloat) : x(xmFloat.x), y(xmFloat.y), z(xmFloat.z) {}

    // Vector operations
    PhysicsVector3D operator+(const PhysicsVector3D& other) const { return PhysicsVector3D(x + other.x, y + other.y, z + other.z); }
    PhysicsVector3D operator-(const PhysicsVector3D& other) const { return PhysicsVector3D(x - other.x, y - other.y, z - other.z); }
    PhysicsVector3D operator*(float scalar) const { return PhysicsVector3D(x * scalar, y * scalar, z * scalar); }
    PhysicsVector3D& operator+=(const PhysicsVector3D& other) { x += other.x; y += other.y; z += other.z; return *this; }
    PhysicsVector3D& operator-=(const PhysicsVector3D& other) { x -= other.x; y -= other.y; z -= other.z; return *this; }
    PhysicsVector3D& operator*=(float scalar) { x *= scalar; y *= scalar; z *= scalar; return *this; }

    // Utility functions
    float Magnitude() const;
    float MagnitudeSquared() const { return x * x + y * y + z * z; }
    PhysicsVector3D Normalized() const;
    float Dot(const PhysicsVector3D& other) const { return x * other.x + y * other.y + z * other.z; }
    PhysicsVector3D Cross(const PhysicsVector3D& other) const;

    // Conversion to XMFLOAT3
    XMFLOAT3 ToXMFLOAT3() const { return XMFLOAT3(x, y, z); }
};

// Curved path structure for 2D coordinates
struct CurvedPath2D {
    std::vector<PhysicsVector2D> coordinates;                                   // Path coordinate points
    std::vector<float> tangents;                                                // Tangent angles at each point
    std::vector<float> curvatures;                                              // Curvature values at each point
    float totalLength;                                                          // Total path length
    bool isLooped;                                                              // Whether path forms a closed loop

    // Constructor
    CurvedPath2D() : totalLength(0.0f), isLooped(false) { coordinates.reserve(MAX_PATH_COORDINATES); }

    // Path manipulation methods
    void AddPoint(const PhysicsVector2D& point);
    void CalculateTangentsAndCurvatures();
    PhysicsVector2D GetPointAtDistance(float distance) const;
    PhysicsVector2D GetTangentAtDistance(float distance) const;
    void Clear();
};

// Curved path structure for 3D coordinates
struct CurvedPath3D {
    std::vector<PhysicsVector3D> coordinates;                                   // Path coordinate points
    std::vector<PhysicsVector3D> tangents;                                      // Tangent vectors at each point
    std::vector<float> curvatures;                                              // Curvature values at each point
    float totalLength;                                                          // Total path length
    bool isLooped;                                                              // Whether path forms a closed loop

    // Constructor
    CurvedPath3D() : totalLength(0.0f), isLooped(false) { coordinates.reserve(MAX_PATH_COORDINATES); }

    // Path manipulation methods
    void AddPoint(const PhysicsVector3D& point);
    void CalculateTangentsAndCurvatures();
    PhysicsVector3D GetPointAtDistance(float distance) const;
    PhysicsVector3D GetTangentAtDistance(float distance) const;
    void Clear();
};

// Reflection data structure
struct ReflectionData {
    PhysicsVector3D incomingVelocity;                                           // Velocity before reflection
    PhysicsVector3D surfaceNormal;                                              // Surface normal at reflection point
    PhysicsVector3D reflectedVelocity;                                          // Velocity after reflection
    float restitution;                                                          // Bounce coefficient (0 = no bounce, 1 = perfect bounce)
    float friction;                                                             // Surface friction coefficient
    float energyLoss;                                                           // Energy lost in collision

    // Constructor
    ReflectionData() : restitution(DEFAULT_RESTITUTION), friction(DEFAULT_FRICTION), energyLoss(0.0f) {}
};

// Gravity field structure for variable intensity
struct GravityField {
    PhysicsVector3D center;                                                     // Center of gravity source
    float mass;                                                                 // Mass of gravity source
    float radius;                                                               // Effective radius of gravity field
    float intensity;                                                            // Gravity intensity multiplier
    bool isBlackHole;                                                           // Special handling for black holes

    // Constructor
    GravityField() : mass(1.0f), radius(1000.0f), intensity(1.0f), isBlackHole(false) {}

    // Calculate gravity force at distance
    float CalculateGravityForce(float distance) const;
    PhysicsVector3D CalculateGravityVector(const PhysicsVector3D& position) const;
};

// Physics body structure for collision and movement
struct PhysicsBody {
    PhysicsVector3D position;                                                   // Current position
    PhysicsVector3D velocity;                                                   // Current velocity
    PhysicsVector3D acceleration;                                               // Current acceleration
    PhysicsVector3D angularVelocity;                                            // Rotational velocity
    float mass;                                                                 // Body mass
    float inverseMass;                                                          // Precomputed inverse mass (1/mass)
    float restitution;                                                          // Bounce coefficient
    float friction;                                                             // Friction coefficient
    float drag;                                                                 // Air resistance coefficient
    bool isStatic;                                                              // Whether body is immovable
    bool isActive;                                                              // Whether body participates in physics

    // Constructor
    PhysicsBody() : mass(1.0f), inverseMass(1.0f), restitution(DEFAULT_RESTITUTION),
        friction(DEFAULT_FRICTION), drag(DEFAULT_AIR_RESISTANCE),
        isStatic(false), isActive(true) {
    }

    // Set mass and automatically calculate inverse mass
    void SetMass(float newMass);

    // Apply force to the body
    void ApplyForce(const PhysicsVector3D& force);
    void ApplyImpulse(const PhysicsVector3D& impulse);

    // Integration methods
    void IntegrateVelocity(float deltaTime);
    void IntegratePosition(float deltaTime);
};

// Collision contact point structure
struct ContactPoint {
    PhysicsVector3D position;                                                   // Contact position in world space
    PhysicsVector3D normal;                                                     // Contact normal (pointing from A to B)
    float penetrationDepth;                                                     // How deep objects are penetrating
    float restitution;                                                          // Combined restitution coefficient
    float friction;                                                             // Combined friction coefficient

    // Constructor
    ContactPoint() : penetrationDepth(0.0f), restitution(DEFAULT_RESTITUTION), friction(DEFAULT_FRICTION) {}
};

// Collision manifold structure
struct CollisionManifold {
    PhysicsBody* bodyA;                                                         // First colliding body
    PhysicsBody* bodyB;                                                         // Second colliding body
    std::vector<ContactPoint> contacts;                                         // Contact points
    PhysicsVector3D normal;                                                     // Collision normal
    float separatingVelocity;                                                   // Relative velocity along normal

    // Constructor
    CollisionManifold() : bodyA(nullptr), bodyB(nullptr), separatingVelocity(0.0f) { contacts.reserve(MAX_COLLISION_CONTACTS); }

    // Add contact point to manifold
    void AddContact(const ContactPoint& contact);

    // Resolve collision
    void ResolveCollision();
};

// Ragdoll joint structure
struct RagdollJoint {
    PhysicsBody* bodyA;                                                         // First connected body
    PhysicsBody* bodyB;                                                         // Second connected body
    PhysicsVector3D anchorA;                                                    // Anchor point on body A
    PhysicsVector3D anchorB;                                                    // Anchor point on body B
    float minAngle;                                                             // Minimum joint angle (radians)
    float maxAngle;                                                             // Maximum joint angle (radians)
    float stiffness;                                                            // Joint stiffness
    float damping;                                                              // Joint damping
    bool isActive;                                                              // Whether joint is active

    // Constructor
    RagdollJoint() : bodyA(nullptr), bodyB(nullptr), minAngle(-XM_PI), maxAngle(XM_PI),
        stiffness(1000.0f), damping(50.0f), isActive(true) {
    }

    // Apply joint constraints
    void ApplyConstraints();
};

// Audio physics data structure
struct AudioPhysicsData {
    PhysicsVector3D listenerPosition;                                           // Listener position
    PhysicsVector3D sourcePosition;                                             // Sound source position
    PhysicsVector3D sourceVelocity;                                             // Sound source velocity
    float distance;                                                             // Distance between source and listener
    float dopplerShift;                                                         // Doppler effect frequency shift
    float occlusion;                                                            // Occlusion factor (0 = clear, 1 = fully blocked)
    float reverb;                                                               // Reverb intensity
    float volumeFalloff;                                                        // Volume falloff based on distance

    // Constructor
    AudioPhysicsData() : distance(0.0f), dopplerShift(1.0f), occlusion(0.0f), reverb(0.0f), volumeFalloff(1.0f) {}

    // Calculate audio properties
    void CalculateAudioProperties(float speedOfSound = 343.0f);
};

// Particle physics structure
struct PhysicsParticle {
    PhysicsVector3D position;                                                   // Current position
    PhysicsVector3D velocity;                                                   // Current velocity
    PhysicsVector3D acceleration;                                               // Current acceleration
    float life;                                                                 // Particle lifetime
    float mass;                                                                 // Particle mass
    float drag;                                                                 // Air resistance
    bool isActive;                                                              // Whether particle is active

    // Constructor
    PhysicsParticle() : life(1.0f), mass(0.1f), drag(DEFAULT_AIR_RESISTANCE), isActive(false) {}

    // Update particle physics
    void Update(float deltaTime);
};

//==============================================================================
// Physics Class Declaration
//==============================================================================
class Physics {
public:
    // Bounded longitudinal ground motion. Steering/collision remain with the
    // caller; this helper supplies gradual acceleration and stronger braking.
    static float GroundVehicleSpeedStep(float speed, float target, float maximum, bool tracked, float dt);
    // ROAD VEHICLES (bicycle model with a tyre friction limit), shared by every game with wheeled cars.
    // VehicleYawRate: the turn rate (rad/s) of a car at `forwardSpeed` with the front wheels at `steerRad` and the given wheelbase, v / wheelbase * tan(steer), limited so the sideways
    //   acceleration (yaw rate x speed) never exceeds what the tyres can hold (`maxLateralAccel`, m/s^2): past that the car UNDERSTEERS instead of turning tighter than the grip allows.
    // FrictionCircleLateral: the tyres' total grip is one circle: the more of it braking or accelerating uses (`longitudinalAccel`, m/s^2), the less is left for cornering.  Returns the lateral
    //   acceleration still available from `gripAccel` (never below half of it, so a braking car still steers).
    // CornerSpeed: the speed at which a bend of `radius` metres needs `usage` (0..1) of the lateral grip: sqrt(usage * grip * 9.81 * radius).
    // PursuitCornerSpeed: the same for the arc a pure-pursuit driver follows to a point `lateral` metres to the side and `forward` metres ahead (curvature = 2 lateral / distance^2).
    // StopSpeed: the highest speed from which `decel` (m/s^2) stops the car within `distance` metres: sqrt(2 decel distance).
    static float VehicleYawRate(float forwardSpeed, float steerRad, float wheelbase, float maxLateralAccel);
    static float FrictionCircleLateral(float gripAccel, float longitudinalAccel);
    static float CornerSpeed(float radius, float grip, float usage = 0.7f);
    static float PursuitCornerSpeed(float lateral, float forward, float grip, float usage = 0.7f);
    static float StopSpeed(float decel, float distance);
    // Clip a projectile step to its remaining path-length budget; zero means
    // the endpoint is the last valid point, regardless of frame duration.
    static bool LimitProjectileStep(float& dx, float& dy, float& dz, float& remaining);
    // Remaining kinetic effectiveness. Full power through the first fifth of
    // the path, then a smooth fade to zero at the configured range. Rendering
    // and damage use the same factor; no tables, allocation or random sampling.
    static float ProjectilePower(float remaining, float range);
    static bool AccumulateProjectileHit(float& accumulated, float power);
    // Energy-bounded diffuse/specular approximation using startup math tables.
    static float ReflectedLightGain(float cosine, float reflectivity, float roughness);
    // Constructor and destructor
    Physics();
    ~Physics();

    // Initialization and cleanup
    bool Initialize();
    void Cleanup();
    bool IsInitialized() const { return m_bIsInitialized.load(); }

    // Update physics simulation
    void Update(float deltaTime);

    //==========================================================================
    // Curved Path Calculations (2D and 3D)
    //==========================================================================
    // Create curved path from array of points using Catmull-Rom splines
    CurvedPath2D CreateCurvedPath2D(const std::vector<PhysicsVector2D>& controlPoints, int resolution = 100);
    CurvedPath3D CreateCurvedPath3D(const std::vector<PhysicsVector3D>& controlPoints, int resolution = 100);

    // Calculate point on curve at specified time parameter (0.0 to 1.0)
    PhysicsVector2D GetCurvePoint2D(const CurvedPath2D& path, float t) const;
    PhysicsVector3D GetCurvePoint3D(const CurvedPath3D& path, float t) const;

    // Calculate tangent vector at specified point on curve
    PhysicsVector2D GetCurveTangent2D(const CurvedPath2D& path, float t) const;
    PhysicsVector3D GetCurveTangent3D(const CurvedPath3D& path, float t) const;

    // Calculate curve length between two points
    float CalculateCurveLength2D(const CurvedPath2D& path, float startT = 0.0f, float endT = 1.0f) const;
    float CalculateCurveLength3D(const CurvedPath3D& path, float startT = 0.0f, float endT = 1.0f) const;

    //==========================================================================
    // Reflection Path Calculations
    //==========================================================================
    // Calculate reflection based on incoming velocity and surface normal
    ReflectionData CalculateReflection(const PhysicsVector3D& incomingVelocity, const PhysicsVector3D& surfaceNormal,
        float restitution = DEFAULT_RESTITUTION, float friction = DEFAULT_FRICTION);

    // Calculate reflection for 2D scenarios
    PhysicsVector2D CalculateReflection2D(const PhysicsVector2D& incomingVelocity, const PhysicsVector2D& surfaceNormal,
        float restitution = DEFAULT_RESTITUTION);

    // Calculate multiple bounces along a path
    std::vector<PhysicsVector3D> CalculateMultipleBounces(const PhysicsVector3D& startPosition, const PhysicsVector3D& initialVelocity,
        const std::vector<PhysicsVector3D>& surfaceNormals, int maxBounces = 5);

    //==========================================================================
    // Gravity Calculations
    //==========================================================================
    // Add gravity field to simulation
    void AddGravityField(const GravityField& gravityField);
    void RemoveGravityField(int index);
    void ClearGravityFields();

    // Calculate gravity force at position
    PhysicsVector3D CalculateGravityAtPosition(const PhysicsVector3D& position) const;

    // Calculate orbital velocity for circular orbit
    float CalculateOrbitalVelocity(const PhysicsVector3D& position, const GravityField& gravityField) const;

    // Calculate escape velocity from gravity field
    float CalculateEscapeVelocity(const PhysicsVector3D& position, const GravityField& gravityField) const;

    //==========================================================================
    // Bouncing with Inertia and Forces
    //==========================================================================
    // Calculate bouncing trajectory with inertia
    std::vector<PhysicsVector3D> CalculateBouncingTrajectory(const PhysicsVector3D& startPosition, const PhysicsVector3D& initialVelocity,
        float groundHeight, float restitution = DEFAULT_RESTITUTION,
        float drag = DEFAULT_AIR_RESISTANCE, int maxBounces = 10);

    // Calculate final resting position after bouncing
    PhysicsVector3D CalculateRestingPosition(const PhysicsVector3D& startPosition, const PhysicsVector3D& initialVelocity,
        float groundHeight, float restitution = DEFAULT_RESTITUTION,
        float drag = DEFAULT_AIR_RESISTANCE);

    //==========================================================================
    // Collision Detection and Response
    //==========================================================================
    // AABB collision detection
    bool CheckAABBCollision(const PhysicsVector3D& minA, const PhysicsVector3D& maxA,
        const PhysicsVector3D& minB, const PhysicsVector3D& maxB) const;

    // Sphere collision detection
    bool CheckSphereCollision(const PhysicsVector3D& centerA, float radiusA,
        const PhysicsVector3D& centerB, float radiusB) const;

    // Ray-sphere intersection
    bool RaySphereIntersection(const PhysicsVector3D& rayOrigin, const PhysicsVector3D& rayDirection,
        const PhysicsVector3D& sphereCenter, float sphereRadius, float& hitDistance) const;

    // Continuous collision detection (prevents tunneling)
    bool ContinuousCollisionDetection(const PhysicsBody& bodyA, const PhysicsBody& bodyB, float deltaTime) const;

    // Generate collision manifold
    CollisionManifold GenerateCollisionManifold(PhysicsBody& bodyA, PhysicsBody& bodyB) const;

    // Resolve collision response
    void ResolveCollisionResponse(CollisionManifold& manifold);

    //==========================================================================
    // Ragdoll Physics
    //==========================================================================
    // Create ragdoll system
    std::vector<PhysicsBody> CreateRagdoll(const std::vector<PhysicsVector3D>& jointPositions,
        const std::vector<std::pair<int, int>>& connections);

    // Add joint constraint to ragdoll
    void AddRagdollJoint(const RagdollJoint& joint);
    void RemoveRagdollJoint(int index);

    // Update ragdoll physics
    void UpdateRagdoll(std::vector<PhysicsBody>& ragdollBodies, float deltaTime);

    // Apply animation blending to ragdoll
    void BlendRagdollWithAnimation(std::vector<PhysicsBody>& ragdollBodies,
        const std::vector<PhysicsVector3D>& animationPositions, float blendFactor);

    //==========================================================================
    // Newtonian Motion
    //==========================================================================
    // Apply Newton's laws of motion
    void ApplyNewtonianMotion(PhysicsBody& body, const PhysicsVector3D& force, float deltaTime);

    // Calculate projectile motion
    std::vector<PhysicsVector3D> CalculateProjectileMotion(const PhysicsVector3D& startPosition, const PhysicsVector3D& initialVelocity,
        float gravity = DEFAULT_GRAVITY, float drag = DEFAULT_AIR_RESISTANCE,
        float timeStep = 0.016f, float maxTime = 10.0f);

    // Calculate trajectory for given target
    PhysicsVector3D CalculateTrajectoryToTarget(const PhysicsVector3D& startPosition, const PhysicsVector3D& targetPosition,
        float gravity = DEFAULT_GRAVITY, float launchSpeed = 20.0f);

    //==========================================================================
    // Audio Physics
    //==========================================================================
    // Calculate audio properties for 3D sound
    AudioPhysicsData CalculateAudioPhysics(const PhysicsVector3D& listenerPosition, const PhysicsVector3D& sourcePosition,
        const PhysicsVector3D& sourceVelocity = PhysicsVector3D());

    // Calculate Doppler effect
    float CalculateDopplerShift(const PhysicsVector3D& sourceVelocity, const PhysicsVector3D& listenerVelocity,
        const PhysicsVector3D& direction, float speedOfSound = 343.0f) const;

    // Calculate sound occlusion based on obstacles
    float CalculateSoundOcclusion(const PhysicsVector3D& sourcePosition, const PhysicsVector3D& listenerPosition,
        const std::vector<PhysicsVector3D>& obstacles) const;

    // Calculate reverb based on environment
    float CalculateReverb(const PhysicsVector3D& position, float roomSize, float absorptionCoefficient = 0.3f) const;

    //==========================================================================
    // Particle Systems
    //==========================================================================
    // Create particle explosion effect
    std::vector<PhysicsParticle> CreateExplosion(const PhysicsVector3D& center, int particleCount,
        float explosionForce, float particleLifetime = 3.0f);

    // Update particle system physics
    void UpdateParticleSystem(std::vector<PhysicsParticle>& particles, float deltaTime);

    // Apply wind force to particles
    void ApplyWindForce(std::vector<PhysicsParticle>& particles, const PhysicsVector3D& windVelocity);

    // Apply gravity to particles
    void ApplyGravityToParticles(std::vector<PhysicsParticle>& particles, float gravity = DEFAULT_GRAVITY);

    //==========================================================================
    // Physics-based Animation
    //==========================================================================
    // Blend physics simulation with keyframe animation
    PhysicsVector3D BlendPhysicsWithAnimation(const PhysicsVector3D& physicsPosition, const PhysicsVector3D& animationPosition,
        float blendFactor) const;

    // Calculate recoil animation based on force
    PhysicsVector3D CalculateRecoilAnimation(const PhysicsVector3D& force, float mass, float dampening = 0.9f) const;

    // Apply secondary motion (follow-through) to animation
    PhysicsVector3D ApplySecondaryMotion(const PhysicsVector3D& primaryMotion, const PhysicsVector3D& previousSecondary,
        float stiffness = 0.1f, float damping = 0.8f) const;

    //==========================================================================
    // Utility and Debug Methods
    //==========================================================================
    // Get physics statistics
    void GetPhysicsStatistics(int& activeBodyCount, int& collisionCount, int& particleCount) const;

    // Debug visualization data
    std::vector<PhysicsVector3D> GetDebugLines() const { return m_debugLines; }
    void ClearDebugLines() { m_debugLines.clear(); }
    void AddDebugLine(const PhysicsVector3D& start, const PhysicsVector3D& end);

    // Performance profiling
    float GetLastUpdateTime() const { return m_lastUpdateTime; }
    void ResetPerformanceCounters();

    // Collision response helper methods
    void ApplyFrictionImpulse(PhysicsBody& bodyA, PhysicsBody& bodyB, const ContactPoint& contact,
        float combinedFriction, float normalImpulseMagnitude);

    void ApplyPositionCorrection(PhysicsBody& bodyA, PhysicsBody& bodyB, const ContactPoint& contact,
        const PhysicsVector3D& normal);

private:
    // Internal state
    std::atomic<bool> m_bIsInitialized;                                         // Initialization state
    std::atomic<bool> m_bHasCleanedUp;                                          // Cleanup state
    mutable std::mutex m_physicsMutex;                                          // Thread safety mutex

    // Physics simulation data
    std::vector<PhysicsBody> m_physicsBodies;                                   // All physics bodies in simulation
    std::vector<GravityField> m_gravityFields;                                  // Gravity fields affecting simulation
    std::vector<RagdollJoint> m_ragdollJoints;                                  // Ragdoll joint constraints
    std::vector<CollisionManifold> m_collisionManifolds;                       // Current collision manifolds

    // Debug and visualization
    std::vector<PhysicsVector3D> m_debugLines;                                  // Debug line visualization data

    // Performance tracking
    float m_lastUpdateTime;                                                     // Time taken for last update
    std::atomic<int> m_activeBodyCount;                                         // Number of active physics bodies
    std::atomic<int> m_collisionCount;
    std::atomic<int> m_particleCount;                                           // Number of active particles

    // References to required systems
    MathPrecalculation& m_mathPrecalc;                                          // Reference to math precalculation system
    ExceptionHandler& m_exceptionHandler;                                       // Reference to exception handler

    //==========================================================================
    // Internal Helper Methods
    //==========================================================================
    // Catmull-Rom spline interpolation
    PhysicsVector2D CatmullRomInterpolation2D(const PhysicsVector2D& p0, const PhysicsVector2D& p1,
        const PhysicsVector2D& p2, const PhysicsVector2D& p3, float t) const;
    PhysicsVector3D CatmullRomInterpolation3D(const PhysicsVector3D& p0, const PhysicsVector3D& p1,
        const PhysicsVector3D& p2, const PhysicsVector3D& p3, float t) const;

    // Bezier curve interpolation
    PhysicsVector2D BezierInterpolation2D(const PhysicsVector2D& p0, const PhysicsVector2D& p1,
        const PhysicsVector2D& p2, const PhysicsVector2D& p3, float t) const;
    PhysicsVector3D BezierInterpolation3D(const PhysicsVector3D& p0, const PhysicsVector3D& p1,
        const PhysicsVector3D& p2, const PhysicsVector3D& p3, float t) const;

    // Integration methods
    void EulerIntegration(PhysicsBody& body, float deltaTime);
    void VerletIntegration(PhysicsBody& body, float deltaTime);
    void RK4Integration(PhysicsBody& body, float deltaTime);

    // Collision detection helpers
    bool AABBvsAABB(const PhysicsVector3D& minA, const PhysicsVector3D& maxA,
        const PhysicsVector3D& minB, const PhysicsVector3D& maxB) const;
    bool SphereVsSphere(const PhysicsVector3D& centerA, float radiusA,
        const PhysicsVector3D& centerB, float radiusB, ContactPoint& contact) const;
    bool AABBvsSphere(const PhysicsVector3D& aabbMin, const PhysicsVector3D& aabbMax,
        const PhysicsVector3D& sphereCenter, float sphereRadius, ContactPoint& contact) const;

    // Constraint solving
    void SolvePositionConstraints();
    void SolveVelocityConstraints();
    void ApplyImpulseConstraints(CollisionManifold& manifold);

    // Optimization helpers
    void BroadPhaseCollisionDetection();
    void NarrowPhaseCollisionDetection();
    void UpdateSpatialHash();

    // Math utility functions using MathPrecalculation
    float FastMagnitude(const PhysicsVector3D& vector) const;
    PhysicsVector3D FastNormalize(const PhysicsVector3D& vector) const;
    float FastDotProduct(const PhysicsVector3D& a, const PhysicsVector3D& b) const;
    PhysicsVector3D FastCrossProduct(const PhysicsVector3D& a, const PhysicsVector3D& b) const;
    float FastDistance(const PhysicsVector3D& a, const PhysicsVector3D& b) const;

    // Precalculation integration methods
    void InitializePhysicsPrecalculations();
    void UpdateGravityLookupTables();
    void UpdateReflectionTables();
    void UpdateInertiaCoefficients();

    // Memory management
    void AllocatePhysicsMemory();
    void DeallocatePhysicsMemory();
    size_t GetPhysicsMemoryUsage() const;
};

//==============================================================================
// Global Physics Instance Access
//==============================================================================
extern Physics* g_pPhysics;

//==============================================================================
// Physics Utility Macros
//==============================================================================
#define PHYSICS_INSTANCE() (*g_pPhysics)
#define PHYSICS_SAFE_CALL(call) if(g_pPhysics && g_pPhysics->IsInitialized()) { call; }

//==============================================================================
// Debug Preprocessor Directives
//==============================================================================
#if defined(_DEBUG_PHYSICS_)
#define PHYSICS_DEBUG_LOG(level, message) debug.logLevelMessage(level, message)
#define PHYSICS_DEBUG_MSG(level, format, ...) debug.logDebugMessage(level, format, __VA_ARGS__)
#else
#define PHYSICS_DEBUG_LOG(level, message) ((void)0)
#define PHYSICS_DEBUG_MSG(level, format, ...) ((void)0)
#endif

// Record function calls for exception handling
#define PHYSICS_RECORD_FUNCTION() RECORD_FUNCTION_CALL()

// External references
extern Debug debug;
extern ExceptionHandler exceptionHandler;

#pragma warning(pop)
//==============================================================================
// GamePhysics: tiny, dependency-free helpers shared by the vector games (first user: Chess, Ctrl+Shift+F12).
// Plain floats only (no MyVector, no locks, no allocation): safe to call every frame from a game's update loop.
// Documented in Docs/Physics-Example-Usage.md, chapter 19.
//==============================================================================
namespace GamePhysics
{
    struct GroundPose { float height = 0, slope = 0; };
    // Uniform samples cover [-halfWidth,+halfWidth], including both ends.
    // Rigid bases follow the fitted incline while clearing intervening ridges.
    GroundPose FitGroundSupport(const float* heights, int count, float halfWidth);
    float WheelGroundSupport(const float* heights, int count, float radius);
    // Returns landing speed; grounded bodies follow descending ground without
    // acquiring a false jump. Only a positive vertical impulse leaves support.
    float FollowGround(float& y, float& velocityY, bool& grounded, float support, float gravity, float dt);
    struct SwayState { float x = 0, z = 0, vx = 0, vz = 0, fracture = 0, scale = 1; };
    // Angular spring response, blast energy and contact impulses are core
    // physics. Adapters supply mass/material data and collision contacts.
    void SwayStep(SwayState& body, float dt);
    void PushObject(SwayState& body, float objectX, float objectZ, float contactRadius,
        float actorX, float actorZ, float actorVX, float actorVZ, float mass, float dt);
    int BlastObject(SwayState& body, float objectX, float objectY, float objectZ,
        float blastX, float blastY, float blastZ, float radius, float energy, float mass, float toughness);
    // Smooth 0..1 easing curves used for piece moves and camera swings.
    float EaseInOut(float t);                       // slow-fast-slow (smoothstep)
    float EaseOutBack(float t);                     // overshoots slightly, then settles: a piece "landing" on its square
    float HopHeight(float t, float apex);           // parabolic hop: 0 at t = 0 and 1, `apex` at t = 0.5 (the knight's jump)

    // Critically damped spring: moves `x` toward `target` without overshoot or jitter, whatever the frame time.
    // omega = stiffness in 1/seconds (about 6 = lazy camera, 14 = snappy).  Both x and v are updated in place.
    void SpringStep(float& x, float& v, float target, float omega, float dt);

    // A rigid tumbling body (a captured piece, a shard): position, velocity, Euler angles (degrees), spin (degrees / second).
    struct Tumbler
    {
        float px = 0, py = 0, pz = 0;               // position
        float vx = 0, vy = 0, vz = 0;               // velocity
        float rx = 0, ry = 0, rz = 0;               // orientation, degrees
        float wx = 0, wy = 0, wz = 0;               // angular velocity, degrees / second
        float age = 0;                              // seconds since launch
        int   bounces = 0;                          // floor hits so far
        bool  resting = false;                      // true once it has come (almost) to rest on the floor
    };

    // Throws a body from (x,y,z) along the horizontal direction (dirX,dirZ) (need not be unit) with `speed` and an upward kick; spin is random-looking
    // but deterministic from `seed`, so no random-number generator is needed here.
    void TumbleLaunch(Tumbler& b, float x, float y, float z, float dirX, float dirZ, float speed, float up, float spinDegPerSec, unsigned seed);
    void LaunchRockFragment(Tumbler& body, float x, float y, float z, float blastX, float blastZ, float energy, unsigned seed);

    // One step: gravity (units / s^2, positive = down), bounce off the plane y = floorY with `restitution` (0..1), ground friction `friction` (0..1, per bounce) and spin damping.
    // Returns false once the body has come to rest (and then keeps it settled on the floor).
    bool TumbleStep(Tumbler& b, float dt, float floorY, float gravity, float restitution, float friction);

    //------------------------------------------------------------------------------------------------
    // Rigid-box vehicle dynamics in SI units (first user: Deadly Driving).  A body is a solid box with its own inertia tensor, so where it is
    // struck decides how it spins.  Restitution / friction / blast values come from VehicleCrashTables in MathPrecalculation.h.
    //------------------------------------------------------------------------------------------------
    struct RigidBody
    {
        float p[3] = {}, v[3] = {}, w[3] = {};                               // centre of mass (m), velocity (m/s), angular velocity (rad/s), world frame
        float ax[3] = { 1.0f, 0.0f, 0.0f }, ay[3] = { 0.0f, 1.0f, 0.0f }, az[3] = { 0.0f, 0.0f, 1.0f };     // body axes (width, height, length) in the world frame
        float half[3] = {};                                                  // half extents along those axes
        float invMass = 0.0f;                                                // 0: cannot be moved
        float invI[3] = {};                                                  // inverse principal moments of inertia about the body axes
    };
    void  SetBoxBody(RigidBody& b, float mass, float wid, float hgt, float len);                 // mass, half extents and the solid-box inertia
    void  ApplyImpulse(RigidBody& b, const float at[3], const float j[3]);                       // impulse j (N s) at world point `at`: changes v and w
    // Collision impulse between two boxes at world point `at`, unit normal n from a to b, with Newton restitution and Coulomb friction.  Returns the normal impulse.
    float ContactImpulse(RigidBody& a, RigidBody& b, const float at[3], const float n[3], float restitution, float friction);
    // Box corners against the plane y = floorY: lifts the box out and applies the contact impulses.  `hardest` returns the fastest corner's closing speed.
    bool  GroundContact(RigidBody& b, float floorY, float restitution, float friction, float& hardest);
    void  AirDrag(float v[3], float invMass, float area, float dt);                              // quadratic aerodynamic drag (sea-level air, Cd 0.9)
    // Motion written in road coordinates (x = right of the centreline, z = distance along it) on a road of curvature kappa (+ = bends right): adds the apparent
    // accelerations so that a body in free flight travels in a true straight line while the road turns away from under it.
    void  CurvedFrameStep(float kappa, float x, float& vx, float& vz, float dt);
    // Effective gravity in a frame that follows the road's height profile h(s): g + h'' v^2.  It is <= 0 over a crest taken fast enough to take off.
    float CrestGravity(float g, float heightBend, float speedAlong);
}

//==============================================================================
// BilliardPhysics: rigid-sphere billiard dynamics (first user: Pool, Alt+F11).  Plain floats, no allocation, no locks: safe to call every frame from a game's update loop.
// Documented in Docs/Pool-Example-Usage.md and Docs/Physics-Example-Usage.md.
//
// THE MODEL (the one the billiards literature uses - Coriolis / Marlow / Alciatore / Han / Mathavan):
//   * a ball is a solid sphere (inertia I = 2/5 m R^2) with a velocity (x, z) and a full angular velocity (wx, wy, wz): wy is SIDE spin about the vertical, (wx, wz) roll and
//     top / back spin.  Axes: x and z lie in the table's plane, y is up; the cloth touches the ball at (0, -R, 0), so the slip of the contact point is u = (vx + R wz, vz - R wx).
//   * SLIDING: while |u| > 0 the cloth drags with kinetic friction mu_s: v and w change so that u shrinks at 3.5 mu_s g and reaches zero after |u| / (3.5 mu_s g) seconds (solved
//     exactly, so a long step never overshoots).  ROLLING: u = 0, the ball slows by the cloth's rolling resistance mu_r g.  SPIN about the vertical decays by pivoting friction.
//   * BALL / BALL: an impulse along the line of centres with a restitution that falls with speed (BilliardTables), plus a tangential friction impulse from the ball-to-ball
//     friction mu(v) - that is what THROWS an object ball off the line of centres on a cut shot and transfers side spin ("English") between balls.
//   * CUSHIONS: the nose touches the ball ABOVE its centre (cushion height 63.5 % of a diameter), so the contact normal is tilted down by asin(0.27); the full 3D contact impulse
//     (restitution by speed + Coulomb friction against the contact point's slip) gives the real behaviour: running side spin changes the rebound angle, top / back spin kicks the ball.
//   * POCKETS: knife-edged jaw tips are small fixed circles; a ball whose centre enters a pocket's capture circle falls (a short drop animation, then it is gone).
//   * THE CUE STRIKE (Alciatore's model): speed and spin from the cue speed, the tip's offset on the ball's face, and the mass ratio, with a little squirt for side English.
// All tables (restitution, friction, throw) are BilliardTables in MathPrecalculation.h.
//==============================================================================
namespace BilliardPhysics
{
    constexpr int   kMaxBalls = 24, kMaxPockets = 6, kMaxJaws = 16, kMaxEvents = 256;
    constexpr float kGravity = 9.81f, kInertia = 0.4f;                       // inertia = kInertia m R^2

    struct Ball
    {
        float x = 0, z = 0, vx = 0, vz = 0;                                  // position of the centre on the cloth (m), velocity (m/s)
        float wx = 0, wy = 0, wz = 0;                                        // angular velocity (rad/s)
        float q[4] = { 1.0f, 0.0f, 0.0f, 0.0f };                             // orientation (w, x, y, z), turned by the spin every step: the ball's painted pattern rolls with it
        float y = 0, vy = 0;                                                 // height above the resting height (only used while it drops into a pocket)
        int   state = 2;                                                     // 0 on the table, 1 dropping into a pocket, 2 not on the table (off, or not in this game)
        int   pocket = -1;                                                   // the pocket it fell into
        float dropT = 0;
        bool  off = false;                                                   // flew off the table (a jump shot that cleared the rail): event type 4
    };

    // A cloth: how grabby and how slow.  slide = sliding friction, roll = rolling resistance, spin = vertical spin deceleration (rad/s^2), cushionMu = rubber / ball friction.
    struct Cloth { float slide = 0.20f, roll = 0.010f, spin = 22.0f, cushionMu = 0.20f; };

    struct Geometry
    {
        float hx = 1.27f, hz = 0.635f;                                       // half length (x) and half width (z) of the playing surface between the cushion noses
        float R = 0.028575f, mass = 0.17f, cueMass = 0.54f;
        float cushSin = 0.27f, cushCos = 0.9629f;                            // the nose is above the centre: sin(tilt) = (0.635 * 2R - R) / R
        int   pocketN = 0; float px[kMaxPockets] = {}, pz[kMaxPockets] = {}, pcap[kMaxPockets] = {};     // capture circles
        int   jawN = 0;    float jx[kMaxJaws] = {}, jz[kMaxJaws] = {}; float jr = 0.0127f;               // jaw-tip circles
        float cornerSet = 0.08f, sideHalf = 0.065f;                          // the straight cushions stop this far from the corners / this far each side of a side pocket
        bool  sidePockets = true;                                            // snooker and pool tables have them; a carom table would not
    };

    struct Event { int type = 0; int a = -1, b = -1; float speed = 0.0f; };  // type 1 ball / ball (a hit b), 2 ball a hit a cushion, 3 ball a pocketed (b = the pocket), 4 ball a flew off the table
    struct EventLog { Event e[kMaxEvents]; int n = 0; void Add(int type, int a, int b, float speed) { if (n < kMaxEvents) { e[n].type = type; e[n].a = a; e[n].b = b; e[n].speed = speed; ++n; } } };

    // Builds the table geometry: playing surface, ball radius, corner / side pocket mouths (m, measured between the jaw tips), jaw radius.
    inline void MakeGeometry(Geometry& g, float length, float width, float R, float ballMass, float cornerMouth, float sideMouth, float jawR, float cushionHeightRatio = 0.635f)
    {
        g.hx = length * 0.5f; g.hz = width * 0.5f; g.R = R; g.mass = ballMass; g.jr = jawR;
        g.cushSin = (cushionHeightRatio * 2.0f * R - R) / R; if (g.cushSin < 0.0f) g.cushSin = 0.0f; if (g.cushSin > 0.6f) g.cushSin = 0.6f;
        g.cushCos = std::sqrt(1.0f - g.cushSin * g.cushSin);
        const float c = cornerMouth * 0.70710678f;                           // a corner mouth cuts the corner at 45 degrees: each tip lies c from the corner along its cushion
        g.cornerSet = c; g.sideHalf = sideMouth * 0.5f; g.sidePockets = true;
        g.pocketN = 6; g.jawN = 0;
        const float pOut = 0.45f * R;                                        // how far beyond the cushion lines the pocket's drop point lies
        const float sx[2] = { -1.0f, 1.0f };
        int k = 0;
        for (int a = 0; a < 2; ++a)                                          // the four corner pockets
            for (int b = 0; b < 2; ++b)
            {
                g.px[k] = sx[a] * (g.hx + pOut); g.pz[k] = sx[b] * (g.hz + pOut); g.pcap[k] = 0.5f * cornerMouth + 0.55f * R; ++k;
                g.jx[g.jawN] = sx[a] * (g.hx - c); g.jz[g.jawN] = sx[b] * g.hz; ++g.jawN;       // the tip on the long cushion
                g.jx[g.jawN] = sx[a] * g.hx;       g.jz[g.jawN] = sx[b] * (g.hz - c); ++g.jawN; // the tip on the short cushion
            }
        for (int b = 0; b < 2; ++b)                                          // the two side pockets (middle of each long cushion)
        {
            g.px[k] = 0.0f; g.pz[k] = sx[b] * (g.hz + 0.9f * R); g.pcap[k] = 0.5f * sideMouth + 0.20f * R; ++k;
            g.jx[g.jawN] = -g.sideHalf; g.jz[g.jawN] = sx[b] * g.hz; ++g.jawN;
            g.jx[g.jawN] =  g.sideHalf; g.jz[g.jawN] = sx[b] * g.hz; ++g.jawN;
        }
    }

    // Quaternion step: turns the ball's orientation by its angular velocity over h seconds.
    inline void TurnBall(Ball& b, float h)
    {
        const float w = std::sqrt(b.wx * b.wx + b.wy * b.wy + b.wz * b.wz);
        if (w < 1.0e-3f) return;
        const float half = 0.5f * w * h, s = FastTrig::Sin(half) / w, c = FastTrig::Cos(half);
        const float dw = c, dx = b.wx * s, dy = b.wy * s, dz = b.wz * s;
        const float qw = b.q[0], qx = b.q[1], qy = b.q[2], qz = b.q[3];
        float nw = dw * qw - dx * qx - dy * qy - dz * qz, nx = dw * qx + dx * qw + dy * qz - dz * qy;
        float ny = dw * qy - dx * qz + dy * qw + dz * qx, nz = dw * qz + dx * qy - dy * qx + dz * qw;
        const float inv = 1.0f / std::sqrt(nw * nw + nx * nx + ny * ny + nz * nz);
        b.q[0] = nw * inv; b.q[1] = nx * inv; b.q[2] = ny * inv; b.q[3] = nz * inv;
    }

    // ---- the vertical game (implemented in Physics.cpp): a ball that is struck from above, or lands again, meets the slate.  SlateBounce: b.vy < 0 on entry; the slate returns
    //      e x the speed and its friction (mu) acts on the slip of the contact point (spin and speed change).  FlyStep: one step of a ball in the air (gravity, spin kept, a landing bounces). ----
    void SlateBounce(Ball& b, const Geometry& g, float e, float mu);
    void FlyStep(Ball& b, const Geometry& g, float h);
    constexpr float kSlateRestitution = 0.50f, kSlateFriction = 0.20f, kMaxJump = 2.5f;      // ball / slate bounce, slate friction, the fastest take-off (m/s)

    // Cloth friction for one step of h seconds: sliding until the contact point stops slipping, then rolling; vertical spin always decays.
    inline void ClothStep(Ball& b, const Cloth& c, const Geometry& g, float h)
    {
        const float R = g.R;
        float t = h;
        float ux = b.vx + R * b.wz, uz = b.vz - R * b.wx;
        float s = std::sqrt(ux * ux + uz * uz);
        if (s > 1.0e-4f)                                                     // sliding: the slip shrinks at 3.5 mu g, to zero after s / (3.5 mu g)
        {
            const float rate = 3.5f * c.slide * kGravity, tSlip = s / rate, dt1 = (tSlip < t) ? tSlip : t;
            const float ax = -ux / s, az = -uz / s;                          // friction acts against the slip
            b.vx += ax * c.slide * kGravity * dt1; b.vz += az * c.slide * kGravity * dt1;
            const float aw = 2.5f * c.slide * kGravity / R;                  // 5 mu g / (2 R)
            b.wz += ax * aw * dt1;  b.wx += -az * aw * dt1;
            t -= dt1;
            if (t > 1.0e-6f) { b.wz = -b.vx / R; b.wx = b.vz / R; }          // the slip ended inside the step: it rolls exactly
        }
        else if (s > 0.0f) { b.wz = -b.vx / R; b.wx = b.vz / R; }
        if (t > 1.0e-6f)                                                     // rolling resistance for the rest of the step
        {
            const float sp = std::sqrt(b.vx * b.vx + b.vz * b.vz);
            if (sp > 1.0e-5f)
            {
                // rolling resistance eases off as the ball slows (35% of the full value at a crawl, full above 0.15 m/s): the speed then tails off smoothly to a stop instead of ending on a sudden cut-off
                const float ns = sp - c.roll * kGravity * (0.35f + 0.65f * (std::min)(1.0f, sp / 0.15f)) * t;
                if (ns <= 0.0f) { b.vx = b.vz = 0.0f; b.wx = b.wz = 0.0f; }
                else { const float k = ns / sp; b.vx *= k; b.vz *= k; b.wz = -b.vx / R; b.wx = b.vz / R; }
            }
            else { b.vx = b.vz = 0.0f; b.wx = b.wz = 0.0f; }
        }
        if (b.wy != 0.0f)                                                    // side spin turns out slowly (pivoting friction)
        {
            const float d = c.spin * h;
            if (b.wy > d) b.wy -= d; else if (b.wy < -d) b.wy += d; else b.wy = 0.0f;
        }
    }

    // A cushion (or jaw-tip) contact: n = the horizontal unit normal pointing INTO the table.  Returns the speed that went into the rubber (0 = no contact made).
    inline float CushionImpulse(Ball& b, float nx, float nz, const Geometry& g, const Cloth& c, float extraLoss)
    {
        const float R = g.R, cT = g.cushCos, sT = g.cushSin, m = g.mass, I = kInertia * m * R * R;
        const float rx = -R * cT * nx, ry = R * sT, rz = -R * cT * nz;       // the contact point relative to the centre
        const float Nx = cT * nx, Ny = -sT, Nz = cT * nz;                    // the contact normal (from the nose to the centre)
        const float ux = b.vx + (b.wy * rz - b.wz * ry), uy = (b.wz * rx - b.wx * rz), uz = b.vz + (b.wx * ry - b.wy * rx);       // v + w x r
        const float un = ux * Nx + uy * Ny + uz * Nz;
        if (un >= -1.0e-4f) return 0.0f;                                     // already leaving
        const float e = FAST_BILLIARD.CushionRestitution(-un) * (1.0f - extraLoss);
        const float jn = -(1.0f + e) * un * m;                               // r is parallel to N for a sphere, so the effective mass is simply m
        const float tx = ux - un * Nx, ty = uy - un * Ny, tz = uz - un * Nz, tl = std::sqrt(tx * tx + ty * ty + tz * tz);
        float Px = jn * Nx, Py = jn * Ny, Pz = jn * Nz;
        if (tl > 1.0e-5f)                                                    // friction against the slip of the contact point
        {
            const float jf = (std::min)(c.cushionMu * jn, tl * m / 3.5f), k = -jf / tl;
            Px += tx * k; Py += ty * k; Pz += tz * k;
        }
        b.vx += Px / m; b.vz += Pz / m;                                      // (the vertical part is taken by the slate)
        b.wx += (ry * Pz - rz * Py) / I; b.wy += (rz * Px - rx * Pz) / I; b.wz += (rx * Py - ry * Px) / I;
        return -un;
    }

    // Two balls touching: normal impulse with the speed-dependent restitution, tangential friction (throw and spin transfer).  a and b are overlapping or just touching.
    inline bool BallPair(Ball& A, Ball& B, const Geometry& g, float& impactOut)
    {
        const float R = g.R, dx = B.x - A.x, dz = B.z - A.z, d2 = dx * dx + dz * dz, D = 2.0f * R;
        if (d2 >= D * D || d2 < 1.0e-12f) return false;
        const float d = std::sqrt(d2), nx = dx / d, nz = dz / d;
        const float pen = D - d;                                             // push them apart so the overlap does not persist
        A.x -= nx * pen * 0.5f; A.z -= nz * pen * 0.5f; B.x += nx * pen * 0.5f; B.z += nz * pen * 0.5f;
        const float vn = (A.vx - B.vx) * nx + (A.vz - B.vz) * nz;            // approach speed along the line of centres
        if (vn <= 1.0e-4f) return true;                                      // separating: only the overlap was fixed
        const float m = g.mass, I = kInertia * m * R * R;
        const float e = FAST_BILLIARD.BallRestitution(vn);
        const float jn = (1.0f + e) * m * vn * 0.5f;
        const float tx = -nz, tz = nx;                                       // horizontal tangent
        const float ut = (A.vx - B.vx) * tx + (A.vz - B.vz) * tz - R * (A.wy + B.wy);     // slip speed of the contacts (side spin counts)
        const float mu = FAST_BILLIARD.BallFriction(std::fabs(ut));
        float jt = ut * m / 7.0f; const float lim = mu * jn; if (jt > lim) jt = lim; else if (jt < -lim) jt = -lim;
        A.vx -= (jn * nx - jt * tx) / m; A.vz -= (jn * nz - jt * tz) / m;
        B.vx += (jn * nx + jt * tx) / m; B.vz += (jn * nz + jt * tz) / m;
        A.wy += R * jt / I; B.wy += R * jt / I;
        impactOut = vn;
        return true;
    }

    // One physics step of h seconds for every ball.  Returns the fastest speed afterwards (m/s).  Events are logged for the referee and the sound.
    inline float Step(Ball* balls, int n, const Geometry& g, const Cloth& cloth, float h, EventLog* log, int passes)
    {
        const float R = g.R; float fastest = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            Ball& b = balls[i];
            if (b.state == 1)                                                // dropping into a pocket: drawn toward its centre while it falls
            {
                b.dropT += h; b.vy -= 9.81f * h; b.y += b.vy * h;
                const float k = (std::min)(1.0f, h * 14.0f);
                b.x += (g.px[b.pocket] - b.x) * k * 0.5f; b.z += (g.pz[b.pocket] - b.z) * k * 0.5f;
                b.wx *= 0.98f; b.wz *= 0.98f; TurnBall(b, h);
                if (b.dropT > 0.35f) b.state = 2;
                continue;
            }
            if (b.state != 0) continue;
            if (b.y > 0.0f || b.vy > 0.0f) { FlyStep(b, g, h); continue; }     // in the air (a jump shot, a bounce): no cloth friction until it lands
            ClothStep(b, cloth, g, h);
            b.x += b.vx * h; b.z += b.vz * h;
            TurnBall(b, h);
        }
        for (int pass = 0; pass < passes; ++pass)                            // ball / ball (several passes keep a tight rack from squeezing through itself)
            for (int i = 0; i < n; ++i)
            {
                if (balls[i].state != 0) continue;
                for (int j = i + 1; j < n; ++j)
                {
                    if (balls[j].state != 0) continue;
                    if (std::fabs(balls[i].y - balls[j].y) > 1.2f * R) continue;   // one is flying clear over the other
                    float imp = 0.0f;
                    if (BallPair(balls[i], balls[j], g, imp) && imp > 0.0f && log) log->Add(1, i, j, imp);
                }
            }
        for (int i = 0; i < n; ++i)                                          // cushions, jaw tips and pockets
        {
            Ball& b = balls[i]; if (b.state != 0) continue;
            for (int p = 0; p < g.pocketN && b.y < 0.5f * R; ++p)               // the pockets first: a ball whose centre is inside a capture circle falls (not one still flying)
            {
                const float dx = b.x - g.px[p], dz = b.z - g.pz[p];
                if (dx * dx + dz * dz < g.pcap[p] * g.pcap[p])
                {
                    b.state = 1; b.pocket = p; b.dropT = 0.0f; b.y = 0.0f; b.vy = -0.4f; b.vx *= 0.35f; b.vz *= 0.35f;
                    if (log) log->Add(3, i, p, std::sqrt(b.vx * b.vx + b.vz * b.vz));
                    break;
                }
            }
            if (b.state != 0) continue;
            const bool flying = b.y > 0.0f || b.vy > 0.0f;
            const bool overRail = flying && b.y > 0.045f;                    // the ball's underside is above the cushion top: it sails over the rubber (and the jaws)
            for (int k = 0; k < g.jawN && !overRail; ++k)                    // jaw tips: small fixed circles
            {
                const float dx = b.x - g.jx[k], dz = b.z - g.jz[k], rr = R + g.jr, d2 = dx * dx + dz * dz;
                if (d2 < rr * rr && d2 > 1.0e-10f)
                {
                    const float d = std::sqrt(d2), nx = dx / d, nz = dz / d;
                    b.x = g.jx[k] + nx * rr; b.z = g.jz[k] + nz * rr;
                    const float sp = CushionImpulse(b, nx, nz, g, cloth, 0.12f);
                    if (sp > 0.0f && log) log->Add(2, i, -1, sp);
                }
            }
            // straight cushions: long ones (z = +-hz) stop short of the corners and the side pockets, short ones (x = +-hx) of the corners
            const float limX = g.hx - R, limZ = g.hz - R, ax = std::fabs(b.x), az = std::fabs(b.z);
            if (!overRail && az > limZ && ax > g.sideHalf && ax < g.hx - g.cornerSet)
            {
                const float s = (b.z > 0.0f) ? 1.0f : -1.0f; b.z = s * limZ;
                const float sp = CushionImpulse(b, 0.0f, -s, g, cloth, 0.0f); if (sp > 0.0f && log) log->Add(2, i, -1, sp);
            }
            if (!overRail && ax > limX && az < g.hz - g.cornerSet)
            {
                const float s = (b.x > 0.0f) ? 1.0f : -1.0f; b.x = s * limX;
                const float sp = CushionImpulse(b, -s, 0.0f, g, cloth, 0.0f); if (sp > 0.0f && log) log->Add(2, i, -1, sp);
            }
            if (flying && (ax > g.hx + 0.5f * R || az > g.hz + 0.5f * R))    // a flying ball past the cushions: OFF THE TABLE (a foul for the referee), not into a pocket
            {
                b.state = 2; b.off = true; b.vx = b.vz = b.vy = 0.0f; if (log) log->Add(4, i, -1, 0.0f);
                continue;
            }
            if (ax > g.hx + 0.2f || az > g.hz + 0.2f)                        // escaped through a gap: count it as the nearest pocket
            {
                int best = 0; float bd = 1.0e9f;
                for (int p = 0; p < g.pocketN; ++p) { const float dx = b.x - g.px[p], dz = b.z - g.pz[p], d2 = dx * dx + dz * dz; if (d2 < bd) { bd = d2; best = p; } }
                b.state = 1; b.pocket = best; b.dropT = 0.0f; b.y = 0.0f; b.vy = -0.4f; if (log) log->Add(3, i, best, 0.0f);
            }
            const float sp2 = b.vx * b.vx + b.vz * b.vz; const float sp = sp2 > 0.0f ? std::sqrt(sp2) : 0.0f; if (sp > fastest) fastest = sp;
        }
        return fastest;
    }

    // Advances one frame: sub-steps so that the fastest ball never moves more than a quarter of its radius in a step (a 10 m/s break is about 20 steps a frame).
    inline void Advance(Ball* balls, int n, const Geometry& g, const Cloth& cloth, float dt, EventLog* log)
    {
        float fastest = 0.0f;
        for (int i = 0; i < n; ++i) if (balls[i].state == 0) { const float s = std::sqrt(balls[i].vx * balls[i].vx + balls[i].vz * balls[i].vz); if (s > fastest) fastest = s; }
        int steps = static_cast<int>(fastest * dt / (0.25f * g.R)) + 1;
        if (steps > 48) steps = 48;
        const float h = dt / static_cast<float>(steps);
        const int passes = (fastest > 3.0f) ? 3 : (fastest > 0.5f ? 2 : 1);
        for (int s = 0; s < steps; ++s) { const float f = Step(balls, n, g, cloth, h, log, passes); if (f > fastest) fastest = f; }
    }

    // True when nothing on the table moves any more (every ball on the cloth is below `eps` m/s with no meaningful spin and none is falling).
    inline bool AtRest(const Ball* balls, int n, float eps = 0.004f)
    {
        for (int i = 0; i < n; ++i)
        {
            const Ball& b = balls[i];
            if (b.state == 1) return false;
            if (b.state != 0) continue;
            if (b.vx * b.vx + b.vz * b.vz > eps * eps) return false;
            if (b.y > 0.0f || b.vy > 0.0f) return false;                    // still in the air
        }
        return true;
    }

    // The cue strike.  dir = the aim (unit, in the table plane), speed = the cue tip speed (m/s), offA = the tip's sideways offset on the ball's face (m, + = to the shooter's right),
    // offB = its offset up the face (m, + = above centre: top spin, - = below: back spin), both measured on the face the cue sees.  Returns the cue ball's horizontal launch speed.
    // The cue is a real stick with its butt raised by `elev` radians (0 = level, up to about 1.25 = a near-vertical masse stroke): the impulse J travels along the stick, so it also points
    // DOWN into the slate.  The spin is the true angular impulse (contact point x J) / I.  Consequences, all from that one cross product:
    //   * level: plain top / back / side English;  * butt raised: side English adds a spin about the horizontal axis, which makes the ball CURVE on the cloth (masse);
    //   * the downward part drives the ball into the slate, which throws it back up with kSlateRestitution (a JUMP shot) and its friction changes the spin on the way (SlateBounce).
    // The effective mass of the hit grows with the lever arm, so an off-centre hit launches the ball more slowly (Alciatore's cue-ball model).
    constexpr float kCueElevation = 0.07f, kMaxCueElevation = 1.25f, kJumpMinElevation = 0.25f;     // 0.25 rad = about 14 degrees: below it the ball cannot leave the cloth
    inline float Strike(Ball& cue, float dirx, float dirz, float speed, float offA, float offB, const Geometry& g, float elev = kCueElevation)
    {
        const float R = g.R, m = g.mass, M = g.cueMass, I = kInertia * m * R * R;
        const float lim = 0.55f * R, rl = std::sqrt(offA * offA + offB * offB);
        if (rl > lim) { const float k = lim / rl; offA *= k; offB *= k; }       // the tip cannot hit nearer the edge than that without a miscue
        if (elev < 0.0f) elev = 0.0f; else if (elev > kMaxCueElevation) elev = kMaxCueElevation;
        const float ce = std::cos(elev), se = std::sin(elev);
        const float rx = dirz, rz = -dirx;                                     // the shooter's right, as seen on the screen
        const float nx = dirx * ce, ny = -se, nz = dirz * ce;                  // unit direction of the impulse along the cue (forward and down)
        const float ux = dirx * se, uy = ce, uz = dirz * se;                   // "up the ball's face" as the cue sees it (perpendicular to the cue, in its vertical plane)
        const float depth = std::sqrt((std::max)(0.0f, R * R - offA * offA - offB * offB));   // how far back along the cue axis the contact point lies
        const float px = -nx * depth + rx * offA + ux * offB, py = -ny * depth + uy * offB, pz = -nz * depth + rz * offA + uz * offB;   // contact point relative to the centre
        const float lx = py * nz - pz * ny, ly = pz * nx - px * nz, lz = px * ny - py * nx;    // lever = contact point x impulse direction
        const float F = 2.0f * m * speed / (1.0f + m / M + (m / I) * (lx * lx + ly * ly + lz * lz));   // impulse magnitude (N s)
        const float squirt = 0.040f * (offA / R);                              // a little deflection AWAY from the side the tip hit
        float dx = dirx - rx * squirt, dz = dirz - rz * squirt; const float dl = std::sqrt(dx * dx + dz * dz); dx /= dl; dz /= dl;
        const float vh = F * ce / m;                                           // the horizontal part of the impulse launches the ball
        cue.vx = dx * vh; cue.vz = dz * vh;
        cue.wx = lx * F / I; cue.wy = ly * F / I; cue.wz = lz * F / I;         // top / back spin, side spin and the elevated-cue masse spin in one cross product
        cue.y = 0.0f; cue.vy = -F * se / m;                                    // the downward part: into the slate ...
        if (cue.vy < -1.0e-3f && elev > kJumpMinElevation)                     // only a steep stroke can throw the ball up; at a normal low cue the slate simply absorbs the downward part (no hop, even on a break)
        {
            SlateBounce(cue, g, kSlateRestitution, kSlateFriction);            // ... which throws the ball back up (a jump) and bites the spin on the way
            if (cue.vy > kMaxJump) cue.vy = kMaxJump;
        }
        else cue.vy = 0.0f;
        return vh;
    }
}

//==============================================================================
// TablePhysics: 2D table-game physics (first user: Classic Pinball).  Plain floats, no allocation, no locks: safe to call every frame from a game's update loop.
// Documented in Docs/Physics-Example-Usage.md (chapter to be added in the docs phase).
//
// THE MODEL (the pieces a ball-on-a-table game needs, in generic form):
//   * a ball is a circle in the 2D plane; the table is segments (walls, rails, gates) and fixed circles (posts, bumpers).  CircleVsSegment is the one collision
//     primitive: closest point on the segment, unit normal out of it, penetration depth.  The caller pushes the ball out and asks DampedBounce2D for the response.
//   * CONTACT RESPONSE: DampedBounce2D damps ONLY the normal component by the restitution and the tangential component by a separate keep factor.  That is the
//     difference from Physics::CalculateReflection2D, which scales the WHOLE velocity by the restitution: a ball rolling along a rail keeps its tangential speed here,
//     and a slow contact does not bounce at all (restSpeed), so a ball can rest on a surface.  A moving surface (a pivot arm) hands its own velocity to the ball.
//   * a PIVOT ARM is a tapered arm on a hinge: rest and up angles, a constant-rate sweep in each direction (a critically damped spring - GamePhysics::SpringStep -
//     starts too slowly to throw a ball), and the surface velocity at any point along the arm from its angular velocity.  CircleVsPivotArm is the arm's collision test.
//   * a ONE-WAY GATE is a segment with a blocking normal: a ball on the side the normal points to collides with it, a ball on the other side passes through.
//   * a CHARGED LAUNCHER is a 1D spring: hold to charge (charge rate), release for a launch speed lerped between a min and a max.  The caller picks the launch direction.
//   * a TILT METER charges a nudge impulse with a cost, decays with time, and reports when the meter crosses its warn and tilt levels; the costs and levels are
//     parameters of the meter, not constants - the policy stays with the caller.
//   * BALL / BALL is the equal-mass impulse of BilliardPhysics::BallPair without the spin: separate the overlap, exchange the normal velocity with a restitution.
//   * a PATH RIDER moves a body along a CurvedPath2D at speed, with a height profile (one height per path coordinate): gravity projected onto the path's slope
//     speeds it up downhill and slows it uphill, so a weak rider rolls back off the start and a strong one runs off the end.  The caller reads the exit tangent
//     and turns the rider's speed back into a free velocity.
//   * a HEIGHT TRANSITION eases a body between two heights (a ramp onto a raised floor, a drop off its edge) with the precalculated ease-in-out table, so it
//     never snaps and ends exactly on its target; a CEILING test says whether a body resting on a surface of height `h` would touch a ceiling at `ceilingH`.
// All arm angles are degrees, measured from +x (FAST_SINCOS_DEG does the lookup, so no std::sin / std::cos runs in the step loop).
//==============================================================================
namespace TablePhysics
{
    // ---- circle vs segment ----
    // The one collision primitive: the closest point on segment a-b to `centre`, the unit normal from the segment toward the centre, and how far the circle of
    // `radius` overlaps the segment.  False when the circle does not touch the segment, or when its centre lies exactly on the segment (no normal exists).
    // The caller pushes the centre out by outPenetration along outNormal, then asks DampedBounce2D for the response (the approach speed it returns is the hit strength).
    inline bool CircleVsSegment(const PhysicsVector2D& centre, float radius, const PhysicsVector2D& a, const PhysicsVector2D& b,
                                PhysicsVector2D& outNormal, float& outPenetration)
    {
        const float dx = b.x - a.x, dy = b.y - a.y, len2 = dx * dx + dy * dy;
        float t = (len2 > 0.0f) ? ((centre.x - a.x) * dx + (centre.y - a.y) * dy) / len2 : 0.0f;
        t = (std::clamp)(t, 0.0f, 1.0f);
        float nx = centre.x - (a.x + dx * t), ny = centre.y - (a.y + dy * t);
        const float d2 = nx * nx + ny * ny;
        if (d2 >= radius * radius || d2 <= 1.0e-8f) return false;
        const float d = std::sqrt(d2);
        outNormal.x = nx / d; outNormal.y = ny / d; outPenetration = radius - d;
        return true;
    }

    // ---- contact response ----
    // Reflects a 2D velocity off a surface with unit normal (nx, ny), damping ONLY the normal component by `restitution` and the tangential component by
    // `tangentialKeep` (1 = no tangential loss; 0.9992 keeps a ball rolling along a rail almost untouched).  (surfaceVx, surfaceVy) is the velocity of the
    // surface at the contact point (0 for a static wall; a moving arm hands its own speed to the ball).  A contact whose normal approach speed is below
    // `restSpeed` does not bounce at all, so a ball can rest on a surface instead of jittering.  Returns the normal approach speed (0 when the ball is
    // already separating).  Compare Physics::CalculateReflection2D, which scales the WHOLE velocity by the restitution: use this one when the tangential
    // speed must survive the hit.
    inline float DampedBounce2D(float& vx, float& vy, float nx, float ny, float restitution, float tangentialKeep,
                                float surfaceVx = 0.0f, float surfaceVy = 0.0f, float restSpeed = 0.0f)
    {
        const float rx = vx - surfaceVx, ry = vy - surfaceVy;
        const float vn = rx * nx + ry * ny;
        if (vn >= 0.0f) return 0.0f;
        const float e = (std::clamp)(restitution, 0.0f, 1.0f);
        const float keep = (std::clamp)(tangentialKeep, 0.0f, 1.0f);
        const float bounce = (-vn > restSpeed) ? e : 0.0f;
        const float tx = rx - vn * nx, ty = ry - vn * ny;
        vx = surfaceVx + tx * keep - nx * vn * bounce;
        vy = surfaceVy + ty * keep - ny * vn * bounce;
        return -vn;
    }

    // ---- pivot / hinge arm ----
    // A tapered arm on a hinge: `restDeg` / `upDeg` are its travel limits (degrees, from +x), `angleDeg` its current angle, `angularVelDeg` its angular
    // velocity in degrees / second (set by the sweep step).  `radiusBase` / `radiusTip` are the arm's half-width at the pivot and at the tip (linear taper).
    // `driven` selects the sweep direction: true sweeps toward `upDeg`, false returns toward `restDeg`.
    struct PivotArm2D
    {
        float px = 0.0f, py = 0.0f;                // pivot position
        float length = 0.0f;                       // pivot to tip
        float restDeg = 0.0f, upDeg = 0.0f;        // travel limits, degrees
        float angleDeg = 0.0f;                     // current angle, degrees
        float angularVelDeg = 0.0f;                // degrees / second (signed, set by PivotSweepStep)
        float radiusBase = 0.0f, radiusTip = 0.0f; // arm half-width at the pivot and at the tip
        bool driven = false;                       // true = sweeping toward upDeg, false = returning toward restDeg
    };

    // Sweeps the arm toward its up angle (driven) or back toward its rest angle at a CONSTANT rate (degrees / second) - full speed at once, unlike a
    // critically damped spring (GamePhysics::SpringStep), so the arm can throw a ball.  Sets angularVelDeg from the angle actually moved (0 at a limit).
    inline void PivotSweepStep(PivotArm2D& arm, float dt, float upRateDeg, float downRateDeg)
    {
        if (dt <= 0.0f) { arm.angularVelDeg = 0.0f; return; }
        const float target = arm.driven ? arm.upDeg : arm.restDeg;
        const float rate = arm.driven ? upRateDeg : downRateDeg;
        const float before = arm.angleDeg;
        if (arm.angleDeg < target) arm.angleDeg = (std::min)(target, arm.angleDeg + rate * dt);
        else if (arm.angleDeg > target) arm.angleDeg = (std::max)(target, arm.angleDeg - rate * dt);
        arm.angularVelDeg = (arm.angleDeg - before) / dt;
    }

    // The surface velocity of the arm at fraction `t` along it (0 = pivot, 1 = tip), in units / second: the arm's angular velocity times the radius there,
    // perpendicular to the arm.  Feed the contact fraction from CircleVsPivotArm so the ball is hit with the speed of the face it actually touched.
    inline void PivotSurfaceVelocity(const PivotArm2D& arm, float t, float& outVx, float& outVy)
    {
        float s = 0.0f, c = 0.0f;
        FAST_SINCOS_DEG(arm.angleDeg, s, c);
        const float wr = arm.angularVelDeg * 0.01745329252f, r = arm.length * (std::clamp)(t, 0.0f, 1.0f);
        outVx = -s * r * wr; outVy = c * r * wr;
    }

    // Circle vs the (tapered) arm: the closest point on the arm's centreline, with the arm's half-width lerped from radiusBase to radiusTip there, plus the
    // circle's radius.  False when not touching, when the arm has no length, or when the centre lies exactly on the centreline.  outT is the fraction along
    // the arm of the contact (0 pivot, 1 tip) - pass it to PivotSurfaceVelocity for the surface speed at the hit, then to DampedBounce2D as the surface velocity.
    inline bool CircleVsPivotArm(float cx, float cy, float radius, const PivotArm2D& arm,
                                 float& outNx, float& outNy, float& outPenetration, float& outT)
    {
        if (arm.length <= 0.0f) return false;
        float s = 0.0f, c = 0.0f;
        FAST_SINCOS_DEG(arm.angleDeg, s, c);
        float t = ((cx - arm.px) * c + (cy - arm.py) * s) / arm.length;
        t = (std::clamp)(t, 0.0f, 1.0f);
        const float qx = arm.px + c * arm.length * t, qy = arm.py + s * arm.length * t;
        const float rad = arm.radiusBase + (arm.radiusTip - arm.radiusBase) * t + radius;
        float nx = cx - qx, ny = cy - qy;
        const float d2 = nx * nx + ny * ny;
        if (d2 >= rad * rad || d2 <= 1.0e-8f) return false;
        const float d = std::sqrt(d2);
        outNx = nx / d; outNy = ny / d; outPenetration = rad - d; outT = t;
        return true;
    }

    // ---- one-way gate ----
    // A segment with a pass direction: `blockNx` / `blockNy` is the unit normal pointing toward the side the segment BLOCKS from.  A circle on that side
    // collides with it (resolve with CircleVsSegment + DampedBounce2D); a circle on the other side passes through untouched.  A ball that has already
    // passed can never come back through the gate.
    struct OneWaySegment2D
    {
        float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;   // endpoints
        float blockNx = 0.0f, blockNy = 0.0f;               // unit normal toward the blocked side
    };

    // Circle vs a one-way gate: false when the circle is on the pass side (it goes through), otherwise the same test as CircleVsSegment.
    inline bool CircleVsOneWaySegment(float cx, float cy, float radius, const OneWaySegment2D& gate,
                                      float& outNx, float& outNy, float& outPenetration)
    {
        if ((cx - gate.ax) * gate.blockNx + (cy - gate.ay) * gate.blockNy < 0.0f) return false;
        PhysicsVector2D n; float pen = 0.0f;
        if (!CircleVsSegment(PhysicsVector2D(cx, cy), radius, PhysicsVector2D(gate.ax, gate.ay), PhysicsVector2D(gate.bx, gate.by), n, pen)) return false;
        outNx = n.x; outNy = n.y; outPenetration = pen;
        return true;
    }

    // ---- charged spring launcher ----
    // A 1D launcher: hold to charge, release to fire.  `chargeRate` is the charge gained per second held; the launch speed is `minSpeed` at charge 0
    // and `maxSpeed` at charge 1.  The caller picks the launch direction and applies the speed along it.
    struct ChargedLauncher1D
    {
        float charge = 0.0f;                   // 0..1
        float chargeRate = 1.0f;               // charge gained per second held
        float minSpeed = 0.0f, maxSpeed = 0.0f; // launch speed at charge 0 and 1
    };

    // One step of charging while `held` (no charge accumulates when released - the release itself is LauncherRelease, called by the caller).
    inline void LauncherChargeStep(ChargedLauncher1D& l, bool held, float dt)
    {
        if (!held || dt <= 0.0f) return;
        l.charge = (std::min)(1.0f, l.charge + l.chargeRate * dt);
    }

    // The launch speed for the current charge (minSpeed + (maxSpeed - minSpeed) * charge), then the charge resets to 0.
    inline float LauncherRelease(ChargedLauncher1D& l)
    {
        const float speed = l.minSpeed + (l.maxSpeed - l.minSpeed) * (std::clamp)(l.charge, 0.0f, 1.0f);
        l.charge = 0.0f;
        return speed;
    }

    // ---- nudge impulse + tilt meter ----
    // A nudge is an impulse along (dx, dy) of `strength`, charged against a meter that decays with time.  The costs, the decay, and the warn / tilt levels
    // are parameters of the meter - the policy (what a nudge costs, when the machine warns, when it tilts) stays with the caller.
    struct TiltMeter
    {
        float meter = 0.0f;            // 0..tiltLevel (1 = tilt, by convention)
        float decayPerSec = 0.0f;      // meter lost per second
        float warnLevel = 0.6f;        // above this the machine warns (while not tilted)
        float tiltLevel = 1.0f;        // at or above this the machine tilts
        bool tilted = false;
    };

    // The meter fades toward 0 (never below it; a tilted machine stays tilted until the caller clears it).
    inline void TiltMeterDecay(TiltMeter& m, float dt)
    {
        if (dt <= 0.0f) return;
        m.meter = (std::max)(0.0f, m.meter - m.decayPerSec * dt);
    }

    // Charges the meter by `cost`.  Returns true only when this nudge just tilted the machine (sets tilted); the caller reads TiltMeterWarns for the warning.
    inline bool TiltMeterAdd(TiltMeter& m, float cost)
    {
        if (m.tilted) return false;
        m.meter += cost;
        if (m.meter < m.tiltLevel) return false;
        m.tilted = true;
        return true;
    }

    // True when the meter is past its warn level but the machine has not tilted yet.
    inline bool TiltMeterWarns(const TiltMeter& m) { return !m.tilted && m.meter > m.warnLevel; }

    // The nudge impulse itself: adds (dx, dy) * strength to a 2D velocity.  (dx, dy) need not be unit - the strength scales with it.
    inline void ApplyNudge2D(float& vx, float& vy, float dx, float dy, float strength)
    {
        vx += dx * strength; vy += dy * strength;
    }

    // ---- ball vs ball (2D) ----
    // Two equal-mass discs in the 2D plane.  The normal impulse is the same equal-mass model as BilliardPhysics::BallPair, without the spin: separate any
    // overlap, then exchange the normal velocity with restitution `e` (1 = perfectly elastic).  No tangential friction, no spin transfer - a table game
    // that needs those uses BilliardPhysics.  Returns the approach speed along the line of centres (0 when not touching or already separating).
    struct Disc2D
    {
        float x = 0.0f, y = 0.0f;      // centre
        float vx = 0.0f, vy = 0.0f;    // velocity
    };

    inline float BallPair2D(Disc2D& a, Disc2D& b, float radius, float restitution)
    {
        float nx = b.x - a.x, ny = b.y - a.y;
        const float d2 = nx * nx + ny * ny, dMax = 2.0f * radius;
        if (d2 >= dMax * dMax || d2 <= 1.0e-8f) return 0.0f;
        const float d = std::sqrt(d2);
        nx /= d; ny /= d;
        const float push = (dMax - d) * 0.5f;                  // separate the overlap half each
        a.x -= nx * push; a.y -= ny * push; b.x += nx * push; b.y += ny * push;
        const float vn = (b.vx - a.vx) * nx + (b.vy - a.vy) * ny;
        if (vn >= 0.0f) return 0.0f;                           // separating: only the overlap was fixed
        const float e = (std::clamp)(restitution, 0.0f, 1.0f);
        const float j = -(1.0f + e) * 0.5f * vn;                // equal masses: each takes half the impulse
        a.vx -= nx * j; a.vy -= ny * j; b.vx += nx * j; b.vy += ny * j;
        return -vn;
    }

    // ---- path rider ----
    // A body riding a CurvedPath2D at speed, with a height profile: `heights` holds one height per path coordinate (path.coordinates.size() entries;
    // pass nullptr for a flat path).  Gravity projected onto the path's slope speeds the rider up downhill and slows it uphill, so a weak rider rolls
    // back off the start and a strong one runs off the end - the crest behaviour falls out of the height profile, it is not a special case.
    // NOTE for the caller: CreateCurvedPath2D appends the raw control points after its samples, so heights must be built against path.coordinates.size(),
    // not against the sampling resolution; or build the path by AddPoint-ing the samples directly.
    struct PathRider2D
    {
        float dist = 0.0f;   // distance along the path from its start
        float speed = 0.0f;  // units / second along the path (positive = forward)
    };

    // Which segment of the path holds `dist` (segment i runs from coordinates[i-1] to coordinates[i]); outFrac is the fraction along it, outSegLen its length.
    // -1 when the path has fewer than two points or no length.  The walk is linear in the point count - paths are short (tens of points), so this stays cheap at 600 Hz.
    inline int PathSegmentAtDistance(const CurvedPath2D& path, float dist, float& outFrac, float& outSegLen)
    {
        const size_t n = path.coordinates.size();
        if (n < 2 || path.totalLength <= 0.0f) { outFrac = 0.0f; outSegLen = 0.0f; return -1; }
        dist = (std::clamp)(dist, 0.0f, path.totalLength);
        float walked = 0.0f;
        for (size_t i = 1; i < n; ++i)
        {
            const PhysicsVector2D seg = path.coordinates[i] - path.coordinates[i - 1];
            const float len = seg.Magnitude();
            if (len <= 0.0f) continue;
            if (walked + len >= dist)
            {
                outSegLen = len; outFrac = (dist - walked) / len;
                return static_cast<int>(i);
            }
            walked += len;
        }
        outSegLen = 0.0f; outFrac = 1.0f;
        return static_cast<int>(n - 1);
    }

    // Samples a point on the path at arc-length distance `dist`: position, height (lerped from `heights`, one per path coordinate; nullptr = flat) and the
    // unit tangent there.  The caller uses it every step to place the riding body, and at an exit to read the tangent it leaves along.
    inline void PathPointAtDistance(const CurvedPath2D& path, const float* heights, float dist,
                                    float& outX, float& outY, float& outH, float& outTx, float& outTy)
    {
        const size_t n = path.coordinates.size();
        if (n == 0) { outX = outY = outH = 0.0f; outTx = 1.0f; outTy = 0.0f; return; }
        if (n == 1) { outX = path.coordinates[0].x; outY = path.coordinates[0].y; outH = heights ? heights[0] : 0.0f; outTx = 1.0f; outTy = 0.0f; return; }
        float frac = 0.0f, segLen = 0.0f;
        const int i = PathSegmentAtDistance(path, dist, frac, segLen);
        if (i < 1) { outX = path.coordinates[0].x; outY = path.coordinates[0].y; outH = heights ? heights[0] : 0.0f; outTx = 1.0f; outTy = 0.0f; return; }
        const PhysicsVector2D& p0 = path.coordinates[static_cast<size_t>(i) - 1];
        const PhysicsVector2D& p1 = path.coordinates[static_cast<size_t>(i)];
        outX = p0.x + (p1.x - p0.x) * frac; outY = p0.y + (p1.y - p0.y) * frac;
        outH = heights ? heights[static_cast<size_t>(i) - 1] + (heights[static_cast<size_t>(i)] - heights[static_cast<size_t>(i) - 1]) * frac : 0.0f;
        if (segLen > 0.0f) { outTx = (p1.x - p0.x) / segLen; outTy = (p1.y - p0.y) / segLen; }
        else { outTx = 1.0f; outTy = 0.0f; }
    }

    // One step of the rider along `path` under gravity projected onto the height profile (dv/dt = -gravity * dh/ds): climbing slows the rider, falling
    // speeds it up.  Returns 0 while riding, +1 when the rider reaches the end of the path, -1 when it rolls back off the start.  On an exit the rider
    // is left at the endpoint (dist clamped); the caller reads the exit tangent with PathPointAtDistance and turns the rider's speed back into a free
    // velocity.  A minimum speed over a crest, if the game wants one, is the caller's policy (clamp rider.speed after the step) - not part of the rider.
    inline int PathRiderStep(PathRider2D& rider, const CurvedPath2D& path, const float* heights, float gravity, float dt)
    {
        const size_t n = path.coordinates.size();
        if (n < 2 || path.totalLength <= 0.0f || dt <= 0.0f) return 0;
        rider.dist = (std::clamp)(rider.dist, 0.0f, path.totalLength);
        if (heights && gravity != 0.0f)
        {
            float frac = 0.0f, segLen = 0.0f;
            const int i = PathSegmentAtDistance(path, rider.dist, frac, segLen);
            if (i >= 1 && segLen > 0.0f)
            {
                const float slope = (heights[static_cast<size_t>(i)] - heights[static_cast<size_t>(i) - 1]) / segLen;
                rider.speed -= gravity * slope * dt;
            }
        }
        rider.dist += rider.speed * dt;
        if (rider.dist >= path.totalLength) { rider.dist = path.totalLength; return 1; }
        if (rider.dist <= 0.0f) { rider.dist = 0.0f; return -1; }
        return 0;
    }

    // ---- height transitions and ceilings (raised levels / upper floors) ----
    // A body moving between two heights (a ramp onto a raised floor, a drop off its edge) eases from `from` to `target` over `dur` seconds with the
    // precalculated ease-in-out table (FAST_EASE_IN_OUT), so the height never snaps and ends exactly on its target.  The caller starts the transition
    // once (on the level change) and steps it every frame until it settles; stepping a settled transition just returns the target.  Heights are
    // surface heights under the body (its centre is height + radius), never a snap: from and target differ by the step the body is climbing or dropping.
    struct HeightTransition
    {
        float from = 0.0f, target = 0.0f;  // start / end surface heights
        float t = 1.0f;                    // elapsed fraction 0..1 (1 = settled, exactly on target)
        float dur = 0.45f;                 // seconds for the whole ease
    };

    // Starts (or restarts) a transition.  from == target settles at once - no step runs.
    inline void HeightTransitionStart(HeightTransition& tr, float from, float target, float dur = 0.45f)
    {
        tr.from = from; tr.target = target; tr.dur = (dur > 0.0f) ? dur : 0.45f;
        tr.t = (from == target) ? 1.0f : 0.0f;
    }

    // One step of the transition: advances the elapsed fraction by dt and returns the eased height.  Never overshoots the target; at t = 1 the
    // returned height is exactly the target and stays there.  A non-positive dt returns the current eased height without advancing.
    inline float HeightTransitionStep(HeightTransition& tr, float dt)
    {
        if (tr.t >= 1.0f) return tr.target;
        if (dt <= 0.0f) return FAST_EASE_IN_OUT(tr.from, tr.target, tr.t);
        tr.t = (std::min)(1.0f, tr.t + dt / tr.dur);
        return FAST_EASE_IN_OUT(tr.from, tr.target, tr.t);
    }

    // True when the transition has run out (t = 1): the height is exactly the target.
    inline bool HeightTransitionSettled(const HeightTransition& tr) { return tr.t >= 1.0f; }

    // True when a body resting on a surface of height `h` would touch a ceiling at `ceilingH`: its centre is h + radius, its top h + 2 * radius.
    // A body on the lower playfield (h = 0) under a floor at 6 with radius 1.4 clears it (top 2.8 < 6); a body riding a ramp under that floor
    // touches it once its ramp height passes ceilingH - 2 * radius.  The caller decides what to do about it (transfer, block, ignore).
    inline bool CeilingIntersects(float h, float radius, float ceilingH)
    {
        return h + 2.0f * radius > ceilingH;
    }
}
