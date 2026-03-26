#pragma once
#include "mfd/materials.h"
#include "game_math.h"
#include <cstdint>

enum class EventType : uint8_t {
    BOND_FRACTURE,
    ENTITY_CONTACT,
    ENTITY_GROUND_HIT,
    CELL_CARVED,
};

struct SimEvent {
    EventType type;
    MaterialId material_a;
    MaterialId material_b;
    Vec3 position;
    float intensity;
};

struct EventQueue {
    static constexpr int MAX_EVENTS = 256;
    SimEvent events[MAX_EVENTS];
    int count = 0;
    void push(SimEvent e) { if (count < MAX_EVENTS) events[count++] = e; }
    void clear() { count = 0; }
};
