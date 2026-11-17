// App-level tests: the split frame (pollFrame, simulateAsync,
// finishSimulation), BehaviorPlugin and ShapePlugin. They open a real
// window, so ctest runs them with SDL's offscreen video driver.

#include "Test.hpp"

#include <drift/App.hpp>
#include <drift/Commands.hpp>
#include <drift/Log.hpp>
#include <drift/Query.hpp>
#include <drift/components/Behavior.hpp>
#include <drift/components/Shape.hpp>
#include <drift/plugins/BehaviorPlugin.hpp>
#include <drift/plugins/RendererPlugin.hpp>
#include <drift/plugins/ShapePlugin.hpp>
#include <drift/plugins/TilemapPlugin.hpp>
#include <drift/procgen/Generators.hpp>
#include <drift/procgen/TilemapFill.hpp>
#include <drift/resources/TilemapResource.hpp>
#include <drift/resources/RendererResource.hpp>
#include <drift/resources/Time.hpp>

#include <SDL3/SDL.h>

#include <chrono>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace drift;

namespace {

// Stands in for a resource that wraps thread-bound state.
struct BoundRes : Resource {
    bool mainThreadOnly() const override { return true; }
    std::thread::id ranOn;
};

struct Seq : Resource {
    std::vector<std::string> order;
};

struct SlowRes : Resource {
    std::thread::id ranOn;
};

struct OtherRes : Resource {
    std::thread::id ranOn;
};

void slowSystem(ResMut<SlowRes> r) {
    r->ranOn = std::this_thread::get_id();
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
}

void boundSystem(ResMut<BoundRes> b, ResMut<Seq> s) {
    b->ranOn = std::this_thread::get_id();
    s->order.push_back("bound");
}

void afterBound(ResMut<Seq> s) { s->order.push_back("after"); }

void otherSystem(ResMut<OtherRes> o) { o->ranOn = std::this_thread::get_id(); }

void testConfig(App& app) {
    Config& cfg = app.config();
    cfg.window.title = "drift app tests";
    cfg.window.width = 320;
    cfg.window.height = 180;
    cfg.render.vsync = false;
    cfg.app.threads = 4;
}

double seconds(uint64_t ticks) { return double(ticks) / double(SDL_GetPerformanceFrequency()); }

} // namespace

TEST(simulate_async_overlaps_the_caller) {
    App app;
    testConfig(app);
    app.addResource<BoundRes>();
    app.addResource<Seq>();
    app.addResource<SlowRes>();
    app.addResource<OtherRes>();
    app.update<slowSystem>("slow");
    app.postUpdate<boundSystem>("bound");
    app.postUpdate<afterBound>("after_bound");
    app.postUpdate<otherSystem>("other");
    REQUIRE(app.start());

    REQUIRE(app.pollFrame());
    uint64_t t0 = SDL_GetPerformanceCounter();
    app.simulateAsync();
    // The caller's own work, while the simulation runs.
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    uint64_t t1 = SDL_GetPerformanceCounter();
    app.finishSimulation();
    SimulationTiming sim = app.lastSimulation();
    app.endFrame();

    auto main = std::this_thread::get_id();
    CHECK(sim.async);
    CHECK(app.getResource<SlowRes>()->ranOn != main);
    CHECK(app.getResource<OtherRes>()->ranOn != main);
    // Systems on main-thread resources waited for finishSimulation().
    CHECK(app.getResource<BoundRes>()->ranOn == main);
    const auto& order = app.getResource<Seq>()->order;
    REQUIRE(order.size() == 2);
    CHECK(order[0] == "bound");
    CHECK(order[1] == "after");
    // The background part started before the caller finished its work and
    // ran for most of it.
    CHECK(sim.start < t1);
    CHECK(sim.end > t0);
    double overlap = seconds(std::min(sim.end, t1) - std::max(sim.start, t0));
    CHECK(overlap > 0.015);
}

TEST(simulate_runs_on_the_caller) {
    App app;
    testConfig(app);
    app.addResource<BoundRes>();
    app.addResource<Seq>();
    app.addResource<SlowRes>();
    app.addResource<OtherRes>();
    app.postUpdate<boundSystem>("bound");
    app.postUpdate<afterBound>("after_bound");
    REQUIRE(app.start());
    REQUIRE(app.beginFrame());
    app.endFrame();
    CHECK(!app.lastSimulation().async);
    CHECK(app.getResource<BoundRes>()->ranOn == std::this_thread::get_id());
    CHECK(app.getResource<Seq>()->order.size() == 2);
}

namespace {

// Systems that never conflict, more of them than the pool has threads.
int g_flushed = 0;

template<int I> struct Slot : Resource {
    int runs = 0;
};

template<int I> void slotSystem(ResMut<Slot<I>> s, Commands& cmd) {
    ++s->runs;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    cmd.queue([](World&) { ++g_flushed; });
}

constexpr const char* kSlotNames[] = {"slot0", "slot1", "slot2", "slot3",
                                      "slot4", "slot5", "slot6", "slot7"};

template<int... I> void addSlots(App& app, std::integer_sequence<int, I...>) {
    (app.addResource<Slot<I>>(), ...);
    (app.update<slotSystem<I>>(kSlotNames[I]), ...);
}

template<int... I> bool everySlotRan(App& app, int frames, std::integer_sequence<int, I...>) {
    return ((app.getResource<Slot<I>>()->runs == frames) && ...);
}

} // namespace

// A batch of parallel systems larger than the thread count: every thread
// keeps taking systems until the batch is done, and every system's commands
// apply. With two or three threads this used to hang the frame.
TEST(batch_larger_than_the_pool) {
    for (int threads : {2, 3}) {
        g_flushed = 0;
        App app;
        testConfig(app);
        app.config().app.threads = threads;
        auto slots = std::make_integer_sequence<int, 8>{};
        addSlots(app, slots);
        REQUIRE(app.start());
        for (int f = 0; f < 3; ++f) {
            REQUIRE(app.beginFrame());
            app.endFrame();
        }
        CHECK(everySlotRan(app, 3, slots));
        CHECK(g_flushed == 8 * 3);
    }
}

namespace {
void step(App& app, int ms) {
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    REQUIRE(app.beginFrame());
    app.endFrame();
}
} // namespace

TEST(behaviors_lifetime_oscillate_follow) {
    App app;
    testConfig(app);
    app.addPlugin<BehaviorPlugin>();
    REQUIRE(app.start());
    World& w = app.world();
    ComponentId tId = w.componentRegistry().has<Transform2D>() ? w.componentRegistry().get<Transform2D>()
                                                               : w.registerComponent<Transform2D>("Transform2D");
    auto spawnAt = [&](Vec2 p) {
        EntityId e = w.createEntity();
        Transform2D t;
        t.position = p;
        w.set<Transform2D>(e, tId, t);
        return e;
    };
    auto reg = [&](auto value) {
        using T = decltype(value);
        return w.componentRegistry().get<T>();
    };
    EntityId dies = spawnAt({0, 0});
    w.set<Lifetime>(dies, reg(Lifetime{}), Lifetime{0.05f});
    EntityId target = spawnAt({300, 0});
    EntityId follower = spawnAt({0, 0});
    Follow f;
    f.target = target;
    f.speed = 10000.f;
    f.distance = 20.f;
    w.set<Follow>(follower, reg(Follow{}), f);
    EntityId swing = spawnAt({50, 50});
    Oscillate o;
    o.amplitude = {0.f, 10.f};
    o.frequency = 2.f;
    w.set<Oscillate>(swing, reg(Oscillate{}), o);

    step(app, 5);
    CHECK(w.isAlive(dies));
    for (int i = 0; i < 6; ++i) step(app, 20);
    CHECK(!w.isAlive(dies));
    const auto* ft = w.get<Transform2D>(follower, tId);
    REQUIRE(ft);
    CHECK_NEAR(ft->position.x, 280.f, 0.5f);
    const auto* st = w.get<Transform2D>(swing, tId);
    REQUIRE(st);
    CHECK(st->position.x == 50.f);
    CHECK(std::fabs(st->position.y - 50.f) <= 10.001f);
    CHECK(std::fabs(st->position.y - 50.f) > 0.01f);
}

TEST(shape_component_draws) {
    App app;
    testConfig(app);
    app.addPlugin<RendererPlugin>();
    app.addPlugin<ShapePlugin>();
    REQUIRE(app.start());
    World& w = app.world();
    ComponentId tId = w.componentRegistry().get<Transform2D>();
    EntityId e = w.createEntity();
    w.set<Transform2D>(e, tId, Transform2D{});
    Shape2D s;
    s.kind = ShapeKind::Circle;
    s.radius = 20.f;
    w.set<Shape2D>(e, w.componentRegistry().get<Shape2D>(), s);
    // The forms the Shapes page shows.
    Commands& cmd = app.commands();
    cmd.spawn().insert(Transform2D{.position = {480.f, 530.f}},
                       Shape2D{.size = {960.f, 12.f}, .color = {60, 66, 96, 255}});
    cmd.spawn().insert(Transform2D{.position = {200.f, 200.f}},
                       Shape2D{.kind = ShapeKind::Circle, .radius = 40.f,
                               .color = {255, 210, 60, 255}, .outline = 3.f});
    REQUIRE(app.beginFrame());
    app.endFrame();
    // Draw calls are reported for the previous frame.
    REQUIRE(app.beginFrame());
    CHECK(app.getResource<RendererResource>()->drawCalls() > 0);
    app.endFrame();
}

TEST(generated_tilemap_from_grid) {
    App app;
    testConfig(app);
    app.addPlugin<RendererPlugin>();
    app.addPlugin<TilemapPlugin>();
    REQUIRE(app.start());
    auto* renderer = app.getResource<RendererResource>();
    auto* maps = app.getResource<TilemapResource>();
    REQUIRE(renderer && maps);

    // A 32x16 tileset: two 16x16 tiles, ids 1 and 2.
    std::vector<uint8_t> px(32 * 16 * 4, 255);
    TextureHandle tiles = renderer->createTextureFromPixels(px.data(), 32, 16);
    TilemapDesc desc;
    desc.width = 30;
    desc.height = 20;
    desc.tileset = tiles;
    desc.layers = {"Ground", "Walls"};
    TilemapHandle map = maps->createTilemap(desc);
    REQUIRE(map.valid());
    CHECK(maps->mapWidth(map) == 30);
    CHECK(maps->layerCount(map) == 2);
    CHECK(maps->findLayer(map, "Walls") == 1);
    CHECK(!maps->createTilemap(TilemapDesc{}).valid());

    Rng rng(12);
    Grid cave = generateCave(rng, 30, 20);
    const uint32_t wallTiles[] = {0, 2};   // floor empty, wall tile 2
    fillTilemapLayer(*maps, map, 1, cave, wallTiles);
    CHECK(maps->getTile(map, 1, 0, 0) == 2);
    Grid back = gridFromTilemapLayer(*maps, map, 1);
    for (size_t i = 0; i < cave.cells.size(); ++i) CHECK(back.cells[i] == (cave.cells[i] == GridWall ? 2 : 0));

    // Wall tiles merge into collision boxes that cover exactly the walls.
    maps->setLayerCollision(map, 1, true, {2});
    float area = 0.f;
    for (const Rect& r : maps->collisionRects(map)) area += r.w * r.h;
    CHECK(area == float(cave.count(GridWall)) * 256.f);

    REQUIRE(app.beginFrame());
    app.endFrame();
}

namespace {

int g_gameTicks = 0;
int g_pluginTicks = 0;

void gameTick() { ++g_gameTicks; }
void pluginTick() { ++g_pluginTicks; }

class TickPlugin : public Plugin {
public:
    void build(App& app) override { app.update<pluginTick>("plugin_tick"); }
    DRIFT_PLUGIN(TickPlugin)
};

// Holds back every Update system the game added itself, as a pause or an
// editor's edit mode would, from finish().
class HoldGamePlugin : public Plugin {
public:
    void build(App&) override {}
    void finish(App& app) override {
        auto systems = app.systems(Phase::Update);
        for (size_t i = 0; i < systems.size(); ++i) {
            if (systems[i].plugin.empty()) {
                app.addRunCondition(Phase::Update, i, [this](const App&) { return open; });
            }
        }
    }
    DRIFT_PLUGIN(HoldGamePlugin)
    bool open = false;
};

} // namespace

TEST(systems_say_which_plugin_added_them_and_take_more_conditions) {
    g_gameTicks = 0;
    g_pluginTicks = 0;
    App app;
    testConfig(app);
    app.update<gameTick>("game_tick");
    app.addPlugin<TickPlugin>();
    auto* hold = new HoldGamePlugin();
    app.addPlugin(hold);
    REQUIRE(app.start());

    auto systems = app.systems(Phase::Update);
    REQUIRE(systems.size() == 2);
    CHECK(systems[0].name == "game_tick");
    CHECK(systems[0].plugin.empty());
    CHECK(systems[0].phase == Phase::Update);
    CHECK(systems[1].name == "plugin_tick");
    CHECK(systems[1].plugin == "TickPlugin");

    REQUIRE(app.beginFrame());
    app.endFrame();
    CHECK(g_gameTicks == 0);
    CHECK(g_pluginTicks == 1);
    hold->open = true;
    REQUIRE(app.beginFrame());
    app.endFrame();
    CHECK(g_gameTicks == 1);
    CHECK(g_pluginTicks == 2);
}

TEST(a_runner_drives_the_frames_in_place_of_run) {
    g_gameTicks = 0;
    App app;
    testConfig(app);
    app.update<gameTick>("game_tick");
    app.setRunner([](App& a) {
        for (int i = 0; i < 3; ++i) {
            if (!a.beginFrame()) return 1;
            a.endFrame();
        }
        return 7;
    });
    CHECK(app.run() == 7);
    CHECK(g_gameTicks == 3);
}

TEST(log_sinks_get_every_line) {
    std::vector<std::pair<LogLevel, std::string>> got;
    int id = addLogSink([&](LogLevel level, const std::string& line) { got.emplace_back(level, line); });
    DRIFT_LOG_INFO("sink test %d", 1);
    DRIFT_LOG_WARN("sink test %d", 2);
    removeLogSink(id);
    DRIFT_LOG_INFO("sink test %d", 3);
    REQUIRE(got.size() == 2);
    CHECK(got[0].first == LogLevel::Info);
    CHECK(got[0].second == "sink test 1");
    CHECK(got[1].first == LogLevel::Warn);
    CHECK(got[1].second == "sink test 2");
}

#ifdef DRIFT_TEST_WEBGPU
// A headless window renders into a texture with no window on screen. Needs
// a GPU; without one the test says so and passes.
TEST(a_headless_window_renders_into_a_texture) {
    App app;
    testConfig(app);
    app.config().window.headless = true;
    app.config().render.backend = "webgpu";
    app.config().render.clearColor = {1.f, 0.f, 0.f, 1.f};
    app.addPlugin<RendererPlugin>();
    if (!app.start()) {
        std::printf("  (no WebGPU adapter here; skipped)\n");
        return;
    }
    NativeGraphics native = app.nativeGraphics();
    CHECK(std::string(native.backend) == "webgpu");
    CHECK(native.device != nullptr);
    CHECK(native.queue != nullptr);
    app.setFrameSize(64, 32);
    REQUIRE(app.beginFrame());
    app.endFrame();
    auto* renderer = app.getResource<RendererResource>();
    CHECK(renderer->nativeTexture({}) != nullptr);
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(static_cast<SDL_Window*>(app.sdlWindow()), &w, &h);
    CHECK(w == 64);
    CHECK(h == 32);
}
#endif
