#include "OgreStableHeaders.h"
#include "OgreCamera.h"
#include "OgrePass.h"
#include "OgreRenderQueueSortingGrouping.h"
#include "OgreRoot.h"
#include "OgreSceneManager.h"

#include <algorithm>
#include <chrono>
#include <iomanip>
#include <iostream>
#include <random>
#include <vector>

using namespace Ogre;

namespace
{
class BenchRenderable : public Renderable
{
public:
    explicit BenchRenderable(const Vector3& position)
        : mPosition(position)
    {
    }

    const MaterialPtr& getMaterial() const override
    {
        static MaterialPtr material;
        return material;
    }
    void getRenderOperation(RenderOperation&) override {}
    void getWorldTransforms(Matrix4* xform) const override
    {
        xform[0] = Matrix4::IDENTITY;
        xform[0].makeTransform(mPosition, Vector3::UNIT_SCALE, Quaternion::IDENTITY);
    }
    Real getSquaredViewDepth(const Camera* cam) const override
    {
        const Vector3 diff = mPosition - cam->getDerivedPosition();
        if (cam->getSortMode() == SM_DISTANCE)
            return diff.squaredLength();
        return Math::Sqr(cam->getDerivedDirection().dotProduct(diff));
    }
    const LightList& getLights() const override
    {
        static LightList lights;
        return lights;
    }

private:
    Vector3 mPosition;
};

double median(std::vector<double> values)
{
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}
} // namespace

int main()
{
    constexpr size_t objectCount = 1000;
    constexpr size_t frameCount = 200;

    Root root("");
    SceneManager* sceneManager = root.createSceneManager();
    Camera* camera = sceneManager->createCamera("transparent-sort-bench");
    SceneNode* cameraNode = sceneManager->getRootSceneNode()->createChildSceneNode();
    cameraNode->attachObject(camera);
    cameraNode->setPosition(Vector3(0, 0, 0));
    cameraNode->setDirection(Vector3(0, 0, 1));
    camera->setSortMode(SM_DISTANCE);

    std::vector<std::unique_ptr<Pass>> passes;
    for (unsigned short i = 0; i < 16; ++i)
        passes.emplace_back(std::make_unique<Pass>(nullptr, i));

    std::vector<std::unique_ptr<BenchRenderable>> renderables;
    std::mt19937 rng(1234);
    std::uniform_real_distribution<Real> positionDist(-50, 50);
    for (size_t i = 0; i < objectCount; ++i)
        renderables.emplace_back(std::make_unique<BenchRenderable>(
            Vector3(positionDist(rng), positionDist(rng), positionDist(rng) + 100)));

    QueuedRenderableCollection collection;
    collection.addOrganisationMode(QueuedRenderableCollection::OM_SORT_DESCENDING);

    std::vector<double> frameMillis;
    frameMillis.reserve(frameCount);
    for (size_t frame = 0; frame < frameCount; ++frame)
    {
        collection.clear();
        for (size_t i = 0; i < objectCount; ++i)
        {
            const size_t index = (i + frame * 97) % objectCount;
            collection.addRenderable(passes[index % passes.size()].get(),
                                     renderables[index].get());
        }

        const auto start = std::chrono::steady_clock::now();
        collection.sort(camera);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        frameMillis.push_back(
            std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count() / 1e6);
    }

    std::cout << std::fixed << std::setprecision(6)
              << "transparent_sort_bench objects=" << objectCount
              << " frames=" << frameCount << " median_ms=" << median(frameMillis)
              << " min_ms=" << *std::min_element(frameMillis.begin(), frameMillis.end())
              << '\n';
    return 0;
}
