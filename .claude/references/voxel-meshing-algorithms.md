# Voxel Meshing Algorithms Reference

## Per-Vertex Ambient Occlusion

The single biggest visual improvement for voxels. ~100 lines of code.

### Formula

```cpp
int vertexAO(int side1, int side2, int corner) {
    if (side1 && side2) return 0;  // fully occluded (wedge)
    return 3 - (side1 + side2 + corner);
}
// Returns 0-3: 0=dark, 3=fully lit
```

### AO Light Curves

```cpp
// Sharp contrast (dramatic):
const float ao_curve[4] = { 0.2f, 0.6f, 0.8f, 1.0f };
// Subtle (natural):
const float ao_curve[4] = { 0.75f, 0.825f, 0.9f, 1.0f };
```

### Neighbor Lookup

For any face, each vertex has 3 neighbors: 2 sides + 1 corner.
All neighbors are in the plane one step along the face normal.

```cpp
void compute_face_ao(int x, int y, int z, int face, int ao_out[4]) {
    static const int3 normals[6]  = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    static const int3 tangentU[6] = {{0,1,0},{0,1,0},{1,0,0},{1,0,0},{1,0,0},{1,0,0}};
    static const int3 tangentV[6] = {{0,0,1},{0,0,1},{0,0,1},{0,0,1},{0,1,0},{0,1,0}};

    int3 n = normals[face], u = tangentU[face], v = tangentV[face];
    int3 p = {x + n.x, y + n.y, z + n.z};

    static const int du[4] = {0, 1, 1, 0};
    static const int dv[4] = {0, 0, 1, 1};

    for (int i = 0; i < 4; i++) {
        int su = 2 * du[i] - 1, sv = 2 * dv[i] - 1;
        int side1  = is_opaque(p.x + su*u.x, p.y + su*u.y, p.z + su*u.z);
        int side2  = is_opaque(p.x + sv*v.x, p.y + sv*v.y, p.z + sv*v.z);
        int corner = is_opaque(p.x + su*u.x + sv*v.x, p.y + su*u.y + sv*v.y, p.z + su*u.z + sv*v.z);
        ao_out[i] = vertexAO(side1, side2, corner);
    }
}
```

### Quad Flip Fix (prevents AO anisotropy)

```cpp
// ao[0..3] = AO values for the 4 vertices of a quad
if (ao[0] + ao[2] > ao[1] + ao[3]) {
    // Default diagonal: triangles (0,1,2) and (0,2,3)
} else {
    // Flipped diagonal: triangles (1,2,3) and (1,3,0)
}
```

## Greedy Meshing Algorithm

Merges adjacent identical faces into larger quads. Reduces face count to ~6% of naive.

### Pseudocode

```
for each axis d in {0, 1, 2}:
  u = (d+1)%3, v = (d+2)%3

  for each slice along d:
    // Build mask: mask[u][v] = +material (front) or -material (back) or 0 (no face)
    for each (i,j):
      voxelA = behind the face, voxelB = in front
      if A solid, B air:  mask[i][j] = +A.material
      if A air, B solid:  mask[i][j] = -B.material
      else: mask[i][j] = 0

    // Greedy merge within slice
    for j, for i:
      if mask[i][j] == 0: continue
      mat = mask[i][j]

      // Extend width along u
      w = 1
      while i+w < size_u && mask[i+w][j] == mat: w++

      // Extend height along v
      h = 1
      while j+h < size_v:
        ok = true
        for k in 0..w: if mask[i+k][j+h] != mat: ok=false; break
        if !ok: break
        h++

      emit_quad(d, slice, i, j, w, h, mat)

      // Zero merged region
      for dy in 0..h: for dx in 0..w: mask[i+dx][j+dy] = 0
```

### AO + Greedy Interaction

Faces can only merge if they have identical AO at shared vertices. The merge key becomes:
`(materialID, ao0, ao1, ao2, ao3)` — not just materialID.

This breaks up large surfaces at AO boundaries. Expected tradeoff: more quads, correct lighting.

## Packed Vertex Format (8 bytes per face)

For greedy-meshed static chunks:

```
Word 0 (uint32):
  [5:0]   x position        6 bits (0-63)
  [11:6]  y position        6 bits
  [17:12] z position        6 bits
  [23:18] width - 1         6 bits
  [29:24] height - 1        6 bits
  [31:30] vertex AO         2 bits

Word 1 (uint32):
  [15:0]  material ID       16 bits
  [18:16] face normal index  3 bits (0-5: ±X, ±Y, ±Z)
  [26:19] AO packed (4×2b)   8 bits
  [31:27] flags              5 bits
```

Draw as: 1 instance per face, 4 vertices per instance (triangle strip).
Vertex shader uses `SV_VertexID % 4` to select corner.

## Instanced Cube Data (24 bytes per fragment)

For active (moving) fragments:

```cpp
struct VoxelInstance {
    float px, py, pz;   // 12B: world position
    float scale;         //  4B: cell_size
    uint32_t color;      //  4B: RGBA8 packed
    uint32_t _pad;       //  4B: alignment to 24B
};
```

100K instances = 2.4 MB. Draw: `DrawIndexedInstanced(36, N, 0, 0, 0)` with shared unit cube.

## Exterior vs Interior Face Classification

When a rock fractures, newly exposed faces look completely different from the original weathered exterior. The mesher must tag each face so the shader can apply the correct material.

### Classification Rule

A face is **exterior** if the adjacent air cell existed BEFORE the current fracture event. A face is **interior** (fresh fracture) if the air cell was created by bond breakage this frame. During mesh extraction:

```cpp
// For each face between solid cell and air cell:
bool was_air_before_fracture = (cell.flags & CELL_PRE_EXISTING_AIR);
uint8_t face_exposure = was_air_before_fracture ? 1 : 0;
// 1 = exterior (weathered), 0 = interior (fresh fracture)
```

### Per-Vertex Data

Add `exposure` (uint8, 0 or 1) to the vertex format. The greedy mesher can only merge faces with the same exposure value — exterior faces must not merge with interior faces.

### Why This Matters

Real rock: exterior has thousands of years of weathering (dark patina, smooth, rounded edges, lichen). Interior is freshly broken (light, crystalline, rough grain, sharp edges). This visual contrast is what makes breaking rock satisfying. The shader uses triplanar projection with two different texture sets, blended by the exposure value.

### Material-Specific Interior Looks

| Material | Interior Appearance |
|----------|-------------------|
| Stone/granite | Light gray, slight sparkle, crystalline grain |
| Shale | Flat dark gray, layered striations |
| Sandstone | Tan/beige, granular, crumbly texture |
| Copper ore | Greenish-brown with metallic flecks |
| Wood | Pale grain pattern, fibrous |

All interiors share a "plain" baseline but tinted by material. The exterior weathered look is material-independent (dark, smooth, patina).

## Fragment Lifecycle Rendering Strategy

```
INTACT ROCKS:
  → Greedy meshed + baked vertex AO
  → Static mesh, one draw call per chunk
  → Remesh only when voxels change

ACTIVE FRAGMENTS (moving):
  → Instanced cubes, 24 bytes/instance
  → Single DrawIndexedInstanced call
  → Instance buffer updated per frame (cycle=true)

SETTLED DEBRIS (velocity ≈ 0):
  → Promote to greedy-meshed chunk
  → Bake AO into the mesh
  → One draw call per settled chunk
  → Only remesh when new fragments settle
```
