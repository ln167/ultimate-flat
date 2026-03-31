#include "mfd/bonds.h"
#include "mfd/interaction_zone.h"
#include "mfd/voxel_grid.h"
#include "mfd/materials.h"
#include <algorithm>
#include <cmath>
#include <cstring>

void BondSystem::clear() {
    compliance.clear(); force.clear(); lambda.clear();
    rest_distance.clear(); yield_force.clear(); broken.clear();
    cell_a.clear(); cell_b.clear();
    count = 0;
    topology_version++;
}

void BondSystem::invalidate_lambdas() {
    if (count > 0) {
        std::memset(lambda.data(), 0, count * sizeof(float));
    }
    topology_version++;
}

void BondSystem::reserve(uint32_t n) {
    compliance.reserve(n); force.reserve(n); lambda.reserve(n);
    rest_distance.reserve(n); yield_force.reserve(n); broken.reserve(n);
    cell_a.reserve(n); cell_b.reserve(n);
}

float derive_compliance(uint8_t mat_a, uint8_t mat_b, float cell_size) {
    float stiff_a = get_material(static_cast<MaterialId>(mat_a)).stiffness;
    float stiff_b = get_material(static_cast<MaterialId>(mat_b)).stiffness;
    float k_bond = std::min(stiff_a, stiff_b) * cell_size;
    if (k_bond <= 0.0f) return 1e10f; // very compliant if zero stiffness
    return 1.0f / k_bond;
}

float derive_yield(uint8_t mat_a, uint8_t mat_b, float cell_size, Vec3 bond_axis) {
    const auto& ma = get_material(static_cast<MaterialId>(mat_a));
    const auto& mb = get_material(static_cast<MaterialId>(mat_b));
    float G0 = std::min(ma.fracture_energy, mb.fracture_energy);
    float E  = std::min(ma.stiffness, mb.stiffness);
    if (G0 <= 0.0f || E <= 0.0f) return 0.0f;
    float base = std::sqrt(2.0f * G0 * E * cell_size * cell_size * cell_size);

    // Anisotropy: bonds aligned with grain are full strength.
    // Bonds perpendicular to grain are scaled by anisotropy_ratio.
    // Use the weaker (more anisotropic) of the two materials.
    float scale = 1.0f;
    auto apply_aniso = [&](const MaterialDef& m) {
        if (m.anisotropy_ratio >= 1.0f) return; // isotropic, no effect
        float grain_len = len(m.grain_direction);
        if (grain_len < 1e-6f) return; // no grain defined
        Vec3 grain = m.grain_direction * (1.0f / grain_len);
        float alignment = std::abs(dot(bond_axis, grain));
        // alignment: 1.0 = parallel to grain (full strength), 0.0 = perpendicular (weakest)
        float s = m.anisotropy_ratio + (1.0f - m.anisotropy_ratio) * alignment;
        scale = std::min(scale, s);
    };
    apply_aniso(ma);
    apply_aniso(mb);

    return base * scale;
}

void generate_bonds(BondSystem& bonds, const VoxelGrid& grid,
                    const InteractionZone* zone) {
    bonds.clear();

    // When using a zone, estimate from zone volume; otherwise from full grid.
    uint32_t estimated;
    if (zone) {
        int zw = zone->max_x - zone->min_x + 2; // +1 for inclusive, +1 for neighbor layer
        int zh = zone->max_y - zone->min_y + 2;
        int zd = zone->max_z - zone->min_z + 2;
        estimated = static_cast<uint32_t>(zw * zh * zd) * 3;
    } else {
        estimated = static_cast<uint32_t>(grid.cells.size()) * 3 / 8;
    }
    bonds.reserve(estimated);

    // Temporary storage for sorting by color
    struct BondData {
        float compliance, rest_distance, yield_force;
        uint32_t cell_a, cell_b;
        uint8_t color; // axis*2 + parity
    };
    std::vector<BondData> temp;
    temp.reserve(estimated);

    static constexpr int dx[] = {1, 0, 0};
    static constexpr int dy[] = {0, 1, 0};
    static constexpr int dz[] = {0, 0, 1};

    // When zone is set, iterate zone + 1-cell border (to create anchor bonds).
    // Otherwise iterate the entire grid.
    int x_lo = 0, x_hi = grid.dim - 1;
    int y_lo = 0, y_hi = grid.dim - 1;
    int z_lo = 0, z_hi = grid.dim - 1;
    if (zone) {
        x_lo = std::max(0, zone->min_x - 1);
        y_lo = std::max(0, zone->min_y - 1);
        z_lo = std::max(0, zone->min_z - 1);
        x_hi = std::min(grid.dim - 1, zone->max_x + 1);
        y_hi = std::min(grid.dim - 1, zone->max_y + 1);
        z_hi = std::min(grid.dim - 1, zone->max_z + 1);
    }

    for (int z = z_lo; z <= z_hi; z++) {
        for (int y = y_lo; y <= y_hi; y++) {
            for (int x = x_lo; x <= x_hi; x++) {
                auto cell = grid.get(x, y, z);
                if (!is_solid(static_cast<MaterialId>(cell.material_id))) continue;

                for (int d = 0; d < 3; d++) {
                    int nx = x + dx[d], ny = y + dy[d], nz = z + dz[d];
                    if (!grid.in_bounds(nx, ny, nz)) continue;
                    auto neighbor = grid.get(nx, ny, nz);
                    if (!is_solid(static_cast<MaterialId>(neighbor.material_id))) continue;

                    // Zone filter: at least one endpoint must be inside the zone.
                    if (zone && !zone->contains(x, y, z) && !zone->contains(nx, ny, nz))
                        continue;

                    // Color: axis (d) * 2 + parity of cell_a's coordinate on that axis
                    int coord_on_axis = (d == 0) ? x : (d == 1) ? y : z;
                    uint8_t color = static_cast<uint8_t>(d * 2 + (coord_on_axis % 2));

                    // Bond axis: unit vector along the bond direction
                    Vec3 bond_axis = {static_cast<float>(dx[d]),
                                      static_cast<float>(dy[d]),
                                      static_cast<float>(dz[d])};

                    temp.push_back({
                        derive_compliance(cell.material_id, neighbor.material_id, grid.cell_size),
                        grid.cell_size,
                        derive_yield(cell.material_id, neighbor.material_id, grid.cell_size, bond_axis),
                        static_cast<uint32_t>(grid.index(x, y, z)),
                        static_cast<uint32_t>(grid.index(nx, ny, nz)),
                        color
                    });
                }
            }
        }
    }

    // Sort by color for contiguous groups
    std::sort(temp.begin(), temp.end(), [](const BondData& a, const BondData& b) {
        return a.color < b.color;
    });

    // Copy into SoA bond arrays
    bonds.count = static_cast<uint32_t>(temp.size());
    for (auto& t : temp) {
        bonds.compliance.push_back(t.compliance);
        bonds.force.push_back(0.0f);
        bonds.lambda.push_back(0.0f);
        bonds.rest_distance.push_back(t.rest_distance);
        bonds.yield_force.push_back(t.yield_force);
        bonds.broken.push_back(0);
        bonds.cell_a.push_back(t.cell_a);
        bonds.cell_b.push_back(t.cell_b);
    }

    // Compute color_offsets
    for (int c = 0; c < 7; c++) bonds.color_offsets[c] = bonds.count;
    if (!temp.empty()) {
        bonds.color_offsets[0] = 0;
        for (uint32_t i = 1; i < bonds.count; i++) {
            if (temp[i].color != temp[i-1].color) {
                for (int c = temp[i-1].color + 1; c <= temp[i].color; c++) {
                    bonds.color_offsets[c] = i;
                }
            }
        }
        for (int c = temp.back().color + 1; c < 7; c++) {
            bonds.color_offsets[c] = bonds.count;
        }
    }
}
