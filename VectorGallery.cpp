#include "Includes.h"                    // global platform / renderer definitions (must come first)
#include "VectorGallery.h"
#include "Renderer.h"
#include <algorithm>

void VectorGallery::Add(const wchar_t* name, MyShapes::Mesh mesh)
{
    if (!mesh.faces.empty()) m_items.push_back(Item{ name, std::move(mesh) });
}

void VectorGallery::Build()
{
    if (!m_items.empty()) return;
    using namespace MyShapes;
    m_items.reserve(kFlCount + kMaCount + 48);

    // The single models
    Add(L"SHIP", BuildShipMesh());               Add(L"ROCKET", BuildRocketMesh());          Add(L"SAUCER", BuildSaucerMesh());
    Add(L"RAIDER", BuildRaiderMesh());           Add(L"WARSHIP", BuildWarshipMesh());        Add(L"TIE FIGHTER", BuildTieMesh());
    Add(L"BOMB", BuildBombMesh());               Add(L"ROUND BOMB", BuildRoundBombMesh());   Add(L"ROCKET LAUNCHER", BuildRocketLauncherMesh());
    Add(L"FUEL TANK", BuildFuelTankMesh());      Add(L"TURRET", BuildTurretMesh());          Add(L"GUN", BuildGunMesh());
    Add(L"STARBASE", BuildStarbaseMesh());       Add(L"SATURN RINGS", BuildSaturnRingsMesh());
    Add(L"ASTEROID", BuildAsteroidMesh(3, 1234u)); Add(L"ROCK", BuildRockMesh(2, 99u, 0.35f));
    Add(L"MUTANT", BuildMutantMesh());           Add(L"MUTANT UFO", BuildMutantUfoMesh());   Add(L"DRONE", BuildDroneMesh());
    Add(L"HUMAN", BuildHumanMesh());             Add(L"GHOST", BuildGhostMesh());            Add(L"ROBOT", BuildRobotMesh());
    Add(L"DEMON", BuildDemonMesh());             Add(L"GENERATOR", BuildGeneratorMesh());    Add(L"CHEST", BuildChestMesh());
    Add(L"DEATH", BuildDeathMesh());             Add(L"SPIKE BALL", BuildSpikeBallMesh());
    Add(L"MARBLE", BuildMarbleMesh(MyColor(230, 80, 60, 255), MyColor(250, 220, 90, 255)));
    // Primitives
    Add(L"ARROW", BuildArrowMesh());             Add(L"CUBE", BuildCubeMesh());              Add(L"OCTAHEDRON", BuildOctahedronMesh());
    Add(L"BALL", BuildBallMesh());               Add(L"DISC", BuildDiscMesh());              Add(L"CAPSULE", BuildCapsuleMesh(1.6f, 0.4f, 0.25f));
    Add(L"CONE", BuildConeMesh());               Add(L"WEDGE", BuildWedgeMesh());            Add(L"TORUS", BuildTorusMesh());
    Add(L"DOME", BuildDomeMesh());               Add(L"RING", BuildRingMesh());

    // The fleet and the morph add-ons (both are filled as arrays)
    std::vector<Mesh> fleet(kFlCount), addons(kMaCount);
    BuildFleet(fleet.data());
    for (int i = 0; i < kFlCount; ++i) Add((L"FLEET " + std::to_wstring(i + 1)).c_str(), std::move(fleet[static_cast<size_t>(i)]));
    BuildMorphAddons(addons.data());
    for (int i = 0; i < kMaCount; ++i) Add((L"ADD-ON " + std::to_wstring(i + 1)).c_str(), std::move(addons[static_cast<size_t>(i)]));
    Step(0);
}

void VectorGallery::Step(int by)
{
    const int n = Count();
    if (n == 0) return;
    m_current = ((m_current + by) % n + n) % n;
    m_caption = m_items[static_cast<size_t>(m_current)].name + L"   " + std::to_wstring(m_current + 1) + L" / " + std::to_wstring(n);
}

void VectorGallery::Render(Renderer& r, float w, float h, float dt)
{
    Build();
    if (m_items.empty()) return;
    m_time += dt;
    const MyShapes::Mesh& mesh = m_items[static_cast<size_t>(m_current)].mesh;

    // The camera circles the model at a distance taken from its bounding radius, so every model fills about the same area.
    m_vr.BeginFrame(w, h);
    m_vr.ApplyCamera(MyVector(0.0f, 0.0f, 0.0f), 20.0f, m_time * 30.0f, (std::max)(0.5f, mesh.radius) * 3.2f);
    m_vr.SubmitMesh(mesh, MyGeom::Mat3::FromQuat(MyQuaternion()), MyVector(1.0f, 1.0f, 1.0f), MyVector(0.0f, 0.0f, 0.0f), MyColor(120, 190, 255, 255));
    m_vr.Flush(r);
    MyVectorText::DrawUiText(r, m_caption, w * 0.5f, h * 0.92f, h * 0.028f, MyColor(255, 255, 255, 255), true, w * 0.9f);
}
