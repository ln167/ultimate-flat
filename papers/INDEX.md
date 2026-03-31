# Papers Index

Reference papers for the physics solver architecture.
See `docs/solver-theory.md` for how these relate to the 6 optimization axes.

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

## Source Code Repositories

| Paper | Repo | Language |
|---|---|---|
| MGPBD | [github.com/chunleili/mgpbd](https://github.com/chunleili/mgpbd) | C++ |
| DOT | [github.com/penn-graphics-research/DOT](https://github.com/penn-graphics-research/DOT) | C++ |
| IPC | [github.com/ipc-sim/IPC](https://github.com/ipc-sim/IPC) | C++ |
| GPU MPM | [github.com/WindQAQ/MPM](https://github.com/WindQAQ/MPM) | CUDA |
