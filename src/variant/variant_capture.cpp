// Variant Capture -- saves grid + entity state per frame.
// Replay reconstructs surface meshes and renders with the real GPU pipeline.
#include "variant/variant_capture.h"
#include "mfd/simulation.h"
#include "mfd/materials.h"

#include <cstdio>
#include <cstring>

CapturedFrame capture_frame(const Simulation& sim, int frame_number) {
    CapturedFrame f;
    f.frame_number = frame_number;

    int dim = sim.grid.dim;
    uint32_t total = static_cast<uint32_t>(dim * dim * dim);

    // 1. Grid state: one material byte per cell
    f.grid_materials.resize(total);
    for (uint32_t i = 0; i < total; i++) {
        int x = i % dim;
        int y = (i / dim) % dim;
        int z = i / (dim * dim);
        f.grid_materials[i] = sim.grid.get(x, y, z).material_id;
    }

    // 2. Entity states with full shape data
    f.entities.reserve(sim.entities.size());
    for (const auto& ent : sim.entities) {
        CapturedEntity ce;
        ce.position = ent.position;
        ce.orientation = ent.orientation;
        ce.velocity = ent.velocity;
        ce.half_extents = ent.half_extents;
        ce.material = ent.primary_material;

        // Copy cell offsets from snapshot (fragment shape)
        ce.cell_offsets = ent.snapshot.local_positions;
        ce.cell_materials.resize(ent.snapshot.cells.size());
        for (size_t c = 0; c < ent.snapshot.cells.size(); c++) {
            ce.cell_materials[c] = ent.snapshot.cells[c].material_id;
        }

        f.entities.push_back(std::move(ce));
    }

    return f;
}

// ── Binary format v3: grid state + entity shapes ──

struct CaptureHeader {
    uint32_t magic = 0x43415054; // "CAPT"
    uint32_t version = 3;
    uint32_t frame_count = 0;
    uint32_t seed = 0;
    float cell_size = 0.05f;
    int32_t grid_dim = 48;
    char variant_name[64] = {};
    char scenario_name[64] = {};
};

bool save_capture(const CaptureSequence& seq, const char* path) {
    FILE* f = std::fopen(path, "wb");
    if (!f) return false;

    CaptureHeader hdr;
    hdr.frame_count = static_cast<uint32_t>(seq.frames.size());
    hdr.seed = seq.seed;
    hdr.cell_size = seq.cell_size;
    hdr.grid_dim = seq.grid_dim;
    std::strncpy(hdr.variant_name, seq.variant_name.c_str(), sizeof(hdr.variant_name) - 1);
    std::strncpy(hdr.scenario_name, seq.scenario_name.c_str(), sizeof(hdr.scenario_name) - 1);
    std::fwrite(&hdr, sizeof(hdr), 1, f);

    uint32_t grid_size = static_cast<uint32_t>(hdr.grid_dim * hdr.grid_dim * hdr.grid_dim);

    for (const auto& frame : seq.frames) {
        std::fwrite(&frame.frame_number, sizeof(int), 1, f);

        // Grid materials (fixed size per frame)
        std::fwrite(frame.grid_materials.data(), 1, grid_size, f);

        // Entity count + entity data
        uint32_t ent_count = static_cast<uint32_t>(frame.entities.size());
        std::fwrite(&ent_count, sizeof(uint32_t), 1, f);
        for (const auto& ent : frame.entities) {
            std::fwrite(&ent.position, sizeof(Vec3), 1, f);
            std::fwrite(&ent.orientation, sizeof(Quat), 1, f);
            std::fwrite(&ent.velocity, sizeof(Vec3), 1, f);
            std::fwrite(&ent.half_extents, sizeof(Vec3), 1, f);
            std::fwrite(&ent.material, sizeof(MaterialId), 1, f);

            uint32_t cell_count = static_cast<uint32_t>(ent.cell_offsets.size());
            std::fwrite(&cell_count, sizeof(uint32_t), 1, f);
            std::fwrite(ent.cell_offsets.data(), sizeof(Vec3), cell_count, f);
            std::fwrite(ent.cell_materials.data(), 1, cell_count, f);
        }
    }

    std::fclose(f);
    return true;
}

bool load_capture(CaptureSequence& seq, const char* path) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;

    CaptureHeader hdr;
    if (std::fread(&hdr, sizeof(hdr), 1, f) != 1 || hdr.magic != 0x43415054) {
        std::fclose(f);
        return false;
    }

    seq.variant_name = hdr.variant_name;
    seq.scenario_name = hdr.scenario_name;
    seq.seed = hdr.seed;
    seq.cell_size = hdr.cell_size;
    seq.grid_dim = hdr.grid_dim;
    seq.frames.resize(hdr.frame_count);

    uint32_t grid_size = static_cast<uint32_t>(hdr.grid_dim * hdr.grid_dim * hdr.grid_dim);

    bool ok = true;
    for (uint32_t i = 0; i < hdr.frame_count && ok; i++) {
        auto& frame = seq.frames[i];
        if (std::fread(&frame.frame_number, sizeof(int), 1, f) != 1) { ok = false; break; }

        frame.grid_materials.resize(grid_size);
        if (std::fread(frame.grid_materials.data(), 1, grid_size, f) != grid_size) { ok = false; break; }

        uint32_t ent_count = 0;
        if (std::fread(&ent_count, sizeof(uint32_t), 1, f) != 1) { ok = false; break; }
        frame.entities.resize(ent_count);
        for (uint32_t e = 0; e < ent_count && ok; e++) {
            auto& ent = frame.entities[e];
            if (std::fread(&ent.position, sizeof(Vec3), 1, f) != 1) { ok = false; break; }
            if (std::fread(&ent.orientation, sizeof(Quat), 1, f) != 1) { ok = false; break; }
            if (std::fread(&ent.velocity, sizeof(Vec3), 1, f) != 1) { ok = false; break; }
            if (std::fread(&ent.half_extents, sizeof(Vec3), 1, f) != 1) { ok = false; break; }
            if (std::fread(&ent.material, sizeof(MaterialId), 1, f) != 1) { ok = false; break; }

            uint32_t cell_count = 0;
            if (std::fread(&cell_count, sizeof(uint32_t), 1, f) != 1) { ok = false; break; }
            ent.cell_offsets.resize(cell_count);
            ent.cell_materials.resize(cell_count);
            if (std::fread(ent.cell_offsets.data(), sizeof(Vec3), cell_count, f) != cell_count) { ok = false; break; }
            if (std::fread(ent.cell_materials.data(), 1, cell_count, f) != cell_count) { ok = false; break; }
        }
    }

    std::fclose(f);
    return ok;
}
