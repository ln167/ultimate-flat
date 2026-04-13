# Papers Index

Reference papers for the engine. Physics solver papers relate to the 6 optimization axes (see `docs/solver-theory.md`).
Rendering/LOD papers relate to Nanite-style virtual geometry for terrain.

## Downloaded (PDF in this directory)

| ID | File | Paper | Year | Axis |
|---|---|---|---|---|
| 01 | `01_xpbd_macklin_2016.pdf` | XPBD: Position-Based Simulation of Compliant Constrained Dynamics | 2016 | Foundation |
| 03 | `03_chebyshev_wang_2015.pdf` | Chebyshev Semi-Iterative Approach for Accelerating PD/PBD | 2015 | Conditioning |
| 04 | `04_mgpbd_li_2025.pdf` | MGPBD: A Multigrid Accelerated Global XPBD Solver | 2025 | Conditioning + Solver |
| 05 | `05_affine_body_dynamics_2022.pdf` | Affine Body Dynamics (NSF version) | 2022 | DOF reduction |
| 05b | `05b_affine_body_arxiv.pdf` | Affine Body Dynamics (arXiv full version) | 2022 | DOF reduction |
| 08 | `08_shape_matching_muller_2005.pdf` | Meshless Deformations Based on Shape Matching | 2005 | DOF reduction |
| 10 | `10_DOT_li_2019.pdf` | DOT: Decomposed Optimization Time Integrator | 2019 | Structure |
| 11 | `11_ipc_li_2020.pdf` | Codimensional Incremental Potential Contact | 2020 | Formulation (contact) |
| 13 | `13_skipping_steps_kim_james_2009.pdf` | Skipping Steps with Online Model Reduction | 2009 | Reuse |
| 15 | `15_xpbi_2024.pdf` | XPBI: PBD with Smoothing Kernels for Continuum Inelasticity | 2024 | Formulation |
| 16 | `16_physically_based_shape_matching_2022.pdf` | Physically Based Shape Matching | 2022 | DOF reduction |

## Not downloaded (access via links)

| ID | Paper | Year | Link | Reason |
|---|---|---|---|---|
| 02 | Small Steps in Physics Simulation (Macklin) | 2019 | [matthias-research](https://matthias-research.github.io/pages/publications) | Part of Macklin collection |
| 06 | Projective Dynamics (Bouaziz et al.) | 2014 | [ResearchGate](https://www.researchgate.net/publication/312997517) | Paywalled PDF |
| 07 | Progressive Cholesky for PD cutting/tearing | 2021 | [ResearchGate](https://www.researchgate.net/publication/356957284) | Paywalled PDF |
| 09 | CD-MPM: Continuum Damage MPM | 2019 | [ACM](https://dl.acm.org/doi/10.1145/3306346.3322949) | Paywalled PDF |
| 12 | AVI for Phase-Field Fracture (Jadhav) | 2025 | [Wiley](https://onlinelibrary.wiley.com/doi/10.1002/nme.70025) | Paywalled PDF |
| 14 | Direct PBD for Stiff Rods (Deul) | — | [physicsbasedanimation.com](https://www.physicsbasedanimation.com) | Need specific URL |

## Rendering / Nanite-Style Virtual Geometry (markdown summaries)

| File | Paper | Year | Topic |
|---|---|---|---|
| `nanite_siggraph_2021.md` | A Deep Dive into Nanite Virtualized Geometry (Karis, Stubbe, Wihlidal) | 2021 | Primary Nanite reference — full pipeline |
| `journey_to_nanite_hpg_2022.md` | Journey to Nanite (Karis) | 2022 | Development history, failed approaches, key decisions |
| `virtual_geometry_images_karis_2009.md` | Virtual Geometry Images (Karis) | 2009 | Blog post — conceptual seed of Nanite |
| `geometry_images_gu_2002.md` | Geometry Images (Gu, Gortler, Hoppe) | 2002 | Foundational paper — geometry as 2D arrays |
| `gpu_driven_rendering_siggraph_2015.md` | GPU-Driven Rendering Pipelines (Haar, Aaltonen) | 2015 | Cluster rendering, GPU culling — Nanite ancestor |
| `graphics_pipeline_compute_wihlidal_2016.md` | Optimizing the Graphics Pipeline with Compute (Wihlidal) | 2016 | Per-triangle GPU compute culling (Frostbite) |
| `mesh_shaders_nvidia_2018.md` | Introduction to Turing Mesh Shaders (Kubisch) | 2018 | Meshlet pipeline — hardware cluster rendering |
| `visibility_buffer_burns_2013.md` | The Visibility Buffer (Burns, Hunt) | 2013 | Minimal visibility buffer for deferred shading |
| `quadric_error_metrics_garland_1997.md` | Surface Simplification Using Quadric Error Metrics (Garland, Heckbert) | 1997 | QEM mesh simplification — used by all LOD systems |
| `batched_multi_triangulation_cignoni_2005.md` | Batched Multi Triangulation (Cignoni et al.) | 2005 | DAG of mesh patches — direct Nanite ancestor |
| `quick_vdr_yoon_2004.md` | Quick-VDR (Yoon, Salomon, Gayle, Manocha) | 2004 | Clustered hierarchy of progressive meshes |
| `metis_graph_partitioning_karypis_1998.md` | METIS Graph Partitioning (Karypis, Kumar) | 1998 | Graph partitioning — used by Nanite for clustering |

## Source Code Repositories

| Paper | Repo | Language |
|---|---|---|
| MGPBD | [github.com/chunleili/mgpbd](https://github.com/chunleili/mgpbd) | C++ |
| DOT | [github.com/penn-graphics-research/DOT](https://github.com/penn-graphics-research/DOT) | C++ |
| IPC | [github.com/ipc-sim/IPC](https://github.com/ipc-sim/IPC) | C++ |
| GPU MPM | [github.com/WindQAQ/MPM](https://github.com/WindQAQ/MPM) | CUDA |
