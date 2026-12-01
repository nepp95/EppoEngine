#include "TestSupport/EppoTest.h"

#include "Scene/Entity.h"
#include "Scene/Scene.h"

using namespace Eppo;

#define ValidateDefaultEntity(e)                                                                                                           \
EXPECT_EQ("Entity", e.GetName());                                                                                                    \
EXPECT_TRUE(e.HasComponent<IDComponent>());                                                                                                  \
EXPECT_TRUE(e.HasComponent<TagComponent>());                                                                                                 \
EXPECT_TRUE(e.HasComponent<TransformComponent>());

TEST(Scene, Entity_DefaultConstructorCreatesInvalidEntity)
{
    Entity entity;
    EXPECT_TRUE(!entity);
}

TEST(Scene, Entity_ParamConstructorCreatesValidEntity)
{
    const auto scene = CreateRef<Scene>();
    EP_REQUIRE(scene);

    // The scene constructs the entity, so it must be valid and resolvable through the scene.
    const auto entity = scene->CreateEntity();
    EXPECT_TRUE(entity);
    EXPECT_TRUE(scene->GetEntityByUUID(entity.GetUUID()) == entity);
}

TEST(Scene, Entity_HasComponent)
{
    const auto scene = CreateRef<Scene>();
    EP_REQUIRE(scene);

    auto entity = scene->CreateEntity();
    ValidateDefaultEntity(entity);

    entity.AddComponent<RelationshipComponent>();
    EXPECT_TRUE(entity.HasComponent<RelationshipComponent>());

    (void)entity.RemoveComponent<RelationshipComponent>();
    EXPECT_TRUE(!entity.HasComponent<RelationshipComponent>());
}

TEST(Scene, Entity_TryAddComponent_ReturnsExistingComponent)
{
    const auto scene = CreateRef<Scene>();
    EP_REQUIRE(scene);

    auto entity = scene->CreateEntity();
    ValidateDefaultEntity(entity);

    auto& tag = entity.GetComponent<TagComponent>().Tag;
    tag = "Works";

    auto& result = entity.TryAddComponent<TagComponent>().Tag;
    EXPECT_EQ("Works", result);
}
