# Fixed-step character movement

Link `engine_physics` and include [engine/physics.h](../engine/physics/include/engine/physics.h).
Positions are in meters, Y points up and the character origin sits between the feet.
Submit world-space XZ velocity in meters per second. The command persists until replaced.

```cpp
#include <cmath>
#include "engine/physics.h"

using namespace engine::physics;
World world({.tick_rate = 60});
const auto floor = world.create(Box{{10, .5f, 10}},
                                {.motion = Motion::fixed, .pose = {{0, -.5f, 0}}});
const auto hero = world.create_character({.position = {0, 0, 0}});
world.set_desired_velocity(hero, {2, 0, 0});

// Once per fixed tick, after submitting input for all characters
world.step();
const auto state = world.character_state(hero).value();
const float speed = std::hypot(state.velocity.x, state.velocity.z);
```

Use `state.position` for the actor and `speed` for locomotion. The velocity measures
displacement over the completed tick, including falls, stairs and sliding. Walking
straight into a wall brings horizontal speed to zero even with forward held.
Before the first tick velocity is zero and `grounded` is false. Afterwards `grounded`
means the character has walkable support.

The default collider is an upright, axis-aligned box 1.8 m tall and 0.6 m wide
and deep, with 1 cm of collision padding. Its flat base limits rolling over high
ledges. Set `height` and `half_width` to positive distances. The default
`step_height` of 0.35 m controls both climbing and snapping down to the floor.
Zero disables both assists. The default `max_slope_degrees` is 45, with valid
values from 1 inclusive to 90 exclusive. Invalid settings, nonfinite inputs
and nonzero desired Y velocity throw `std::invalid_argument`.

The world updates virtual characters in creation order before advancing rigid
bodies. Characters test against world bodies. By default they use no rigid-body
slots and pass through one another. With `Settings::solid_characters` enabled,
each character uses one slot for a kinematic body that other characters and
rigid bodies can hit. Planet regions enable this option. Call `world.remove_character(hero)` when
despawning. Default, removed and foreign handles return an empty state and
fail velocity changes or removal. Keep handles on the simulation thread.

## Headless checks

```sh
cmake -S . -B build -DENGINE_BUILD_GRAPHICS=OFF -DENGINE_BUILD_ANIMATION=OFF \
  -DENGINE_BUILD_TERRAIN=OFF -DBUILD_SIEGE=OFF
cmake --build build --parallel 3 --target physics_test impact_test
ctest --test-dir build -R '^(physics|impact)_test$' --output-on-failure
```

[physics_test](../tests/physics.cpp) uses synthetic boxes for ground, steps,
ramps and a wall. Replay compares every tick in two worlds in the same build.
[impact_test](../tests/impact.cpp) checks the existing rigid-body simulation.
