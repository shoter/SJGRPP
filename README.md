# Full test performance on main

Written by the *Performance history* workflow after every full test run on `main` (`utils/debug_harness/perf_history.py`). Raw data: [history.json](history.json).

![Game loop avg](charts/game_loop_ms_avg.svg)

![Game loop p95](charts/game_loop_ms_p95.svg)

![Server memory max](charts/server_mem_mb_max.svg)

![Command round trip p95](charts/command_ms_p95.svg)

## quick

| Commit | Date | Result | Game loop avg | Game loop p95 | Server memory max | Command round trip p95 | Vehicles (max) |
|---|---|---|---|---|---|---|---|
| [`f4da792`](https://github.com/shoter/SJGRPP/commit/f4da792edf60a4471330e107c3d59f5a7eef36de) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51867492899) | 0.08 ms | 0.09 ms | 48.0 MB | 92 ms | 46 |
| [`9add9bf`](https://github.com/shoter/SJGRPP/commit/9add9bf0c01f226a5ec29335e552b0f67d0767bc) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51857430011) | 0.11 ms | 0.16 ms | 57.6 MB | 95 ms | 46 |
| [`dc8eedf`](https://github.com/shoter/SJGRPP/commit/dc8eedf3a9297c6c9638674ef94f32c0164bd432) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51726199607) | 0.08 ms | 0.11 ms | 57.7 MB | 89 ms | 46 |
| [`6f58755`](https://github.com/shoter/SJGRPP/commit/6f587559b5cb625835f9827e01118bd1fc35ba5e) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51608184189) | 0.10 ms | 0.11 ms | 57.6 MB | 90 ms | 46 |
| [`99498b0`](https://github.com/shoter/SJGRPP/commit/99498b0fcb4ee79e2140b2d34bb6e9c8cfe59eb0) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51587150075) | 0.09 ms | 0.11 ms | 48.1 MB | 117 ms | 46 |
| [`d94cde9`](https://github.com/shoter/SJGRPP/commit/d94cde9afc5781fe2c708317a781f8671d22a6e4) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51488660803) | 0.08 ms | 0.09 ms | 48.0 MB | 85 ms | 46 |
| [`5914cb7`](https://github.com/shoter/SJGRPP/commit/5914cb78cc1fca83ee63cd55b3b22d68a32aa019) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51445596827) | 0.06 ms | 0.08 ms | 47.6 MB | 94 ms | 46 |
| [`f32e372`](https://github.com/shoter/SJGRPP/commit/f32e37205b31a92c8f02240fc3cdea1424c8195a) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51419959318) | 0.07 ms | 0.08 ms | 48.0 MB | 84 ms | 46 |
| [`3b6e5ea`](https://github.com/shoter/SJGRPP/commit/3b6e5ead02c04d6b385663e5e497ff3d3bc0f43a) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51371984009) | 0.05 ms | 0.08 ms | 47.9 MB | 84 ms | 46 |
| [`e788b9f`](https://github.com/shoter/SJGRPP/commit/e788b9f5b097af01c077ecadcb1ae6169c9be451) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51350259777) | 0.09 ms | 0.11 ms | 47.7 MB | 89 ms | 46 |
| [`0e2cbfe`](https://github.com/shoter/SJGRPP/commit/0e2cbfe3519fe6a189341168f494b40699f500c5) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51327706600) | 0.09 ms | 0.11 ms | 47.5 MB | 92 ms | 46 |
| [`e72d2bd`](https://github.com/shoter/SJGRPP/commit/e72d2bded70498dc49df0ffde299d9a6fee46c22) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51308933719) | 0.07 ms | 0.08 ms | 47.7 MB | 96 ms | 46 |
| [`3d99f00`](https://github.com/shoter/SJGRPP/commit/3d99f005414cc5b40f55ed250ab7d0e42318ab16) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51282458703) | 0.10 ms | 0.11 ms | 47.5 MB | 92 ms | 46 |
| [`636ddcf`](https://github.com/shoter/SJGRPP/commit/636ddcf694d2b26499e41e1eb9650f548347c079) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51250443368) | 0.05 ms | 0.06 ms | 48.1 MB | 88 ms | 46 |
| [`0cf163f`](https://github.com/shoter/SJGRPP/commit/0cf163f36282aceab948020c1ce446a6678ff144) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51172787439) | 0.09 ms | 0.10 ms | 47.5 MB | 95 ms | 46 |
| [`6f3f17e`](https://github.com/shoter/SJGRPP/commit/6f3f17ec0795235ce35ff311144368b08e81064b) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51080956528) | 0.09 ms | 0.11 ms | 47.3 MB | 84 ms | 46 |
| [`6e585f4`](https://github.com/shoter/SJGRPP/commit/6e585f486f91dca81b4beb9d5a87f95db249e74d) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51050503152) | 0.09 ms | 0.10 ms | 47.4 MB | 88 ms | 46 |
| [`7f5dd5b`](https://github.com/shoter/SJGRPP/commit/7f5dd5bfad4c1efbc337d2503871c2a6b27861fe) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50961454691) | 0.10 ms | 0.11 ms | 47.5 MB | 96 ms | 46 |
| [`2c64887`](https://github.com/shoter/SJGRPP/commit/2c6488720f5704f5f03a4327ecbda24c797ae3e0) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50908103189) | 0.09 ms | 0.10 ms | 47.1 MB | 99 ms | 46 |
| [`6f06c41`](https://github.com/shoter/SJGRPP/commit/6f06c4156235415377cd4944f21b19a1ff47b0fe) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50793872660) | 0.11 ms | 0.13 ms | 47.5 MB | 84 ms | 46 |
| [`9907fd2`](https://github.com/shoter/SJGRPP/commit/9907fd21d3cdda7a83cbb6229071e2d119c958d3) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50755265752) | 0.07 ms | 0.08 ms | 47.8 MB | 93 ms | 46 |
| [`0bfecfe`](https://github.com/shoter/SJGRPP/commit/0bfecfe9b8a888321d32e98fc4c4281d1cd6ba34) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50708827899) | 0.09 ms | 0.10 ms | 47.5 MB | 100 ms | 46 |
| [`7a2e16c`](https://github.com/shoter/SJGRPP/commit/7a2e16c3d5cc980af784e089a3a55704395ee896) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50699929962) | 0.09 ms | 0.10 ms | 47.5 MB | 88 ms | 46 |
| [`e21931d`](https://github.com/shoter/SJGRPP/commit/e21931daacc92a786afe0c03dca7c7dc494ea203) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50676102095) | 0.08 ms | 0.09 ms | 47.3 MB | 91 ms | 46 |
| [`ff7a9a8`](https://github.com/shoter/SJGRPP/commit/ff7a9a89cfaac9c038dfe964b3a3d36a1fb5908e) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50642606656) | 0.10 ms | 0.12 ms | 56.8 MB | 86 ms | 46 |
| [`3bbdc77`](https://github.com/shoter/SJGRPP/commit/3bbdc779483e471626d3c71ca71d4679579408f6) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50635076718) | 0.09 ms | 0.10 ms | 47.5 MB | 91 ms | 46 |
| [`dbd63fb`](https://github.com/shoter/SJGRPP/commit/dbd63fb7e5acf188ffe7591eaa22528052b5d515) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50617464567) | 0.07 ms | 0.09 ms | 47.3 MB | 91 ms | 46 |
| [`ebdb699`](https://github.com/shoter/SJGRPP/commit/ebdb699ffe90ada57cfa4f280698be1211d58d2e) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50607623387) | 0.08 ms | 0.10 ms | 47.5 MB | 93 ms | 46 |
| [`59a5a42`](https://github.com/shoter/SJGRPP/commit/59a5a4272c396e4b59b5452a95b6c7f65d73d5c6) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50552365124) | 0.05 ms | 0.08 ms | 47.2 MB | 83 ms | 46 |
| [`3ea4f0f`](https://github.com/shoter/SJGRPP/commit/3ea4f0fb67fd15eaf8452367d62ed55974f15f7a) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50536544718) | 0.10 ms | 0.11 ms | 47.3 MB | 92 ms | 46 |

## normal

| Commit | Date | Result | Game loop avg | Game loop p95 | Server memory max | Command round trip p95 | Vehicles (max) |
|---|---|---|---|---|---|---|---|
| [`f4da792`](https://github.com/shoter/SJGRPP/commit/f4da792edf60a4471330e107c3d59f5a7eef36de) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51867492899) | 0.07 ms | 0.09 ms | 57.8 MB | 97 ms | 64 |
| [`9add9bf`](https://github.com/shoter/SJGRPP/commit/9add9bf0c01f226a5ec29335e552b0f67d0767bc) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51857430011) | 0.07 ms | 0.10 ms | 57.5 MB | 89 ms | 64 |
| [`dc8eedf`](https://github.com/shoter/SJGRPP/commit/dc8eedf3a9297c6c9638674ef94f32c0164bd432) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51726199607) | 0.06 ms | 0.07 ms | 57.5 MB | 93 ms | 64 |
| [`6f58755`](https://github.com/shoter/SJGRPP/commit/6f587559b5cb625835f9827e01118bd1fc35ba5e) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51608184189) | 0.06 ms | 0.08 ms | 58.2 MB | 117 ms | 64 |
| [`99498b0`](https://github.com/shoter/SJGRPP/commit/99498b0fcb4ee79e2140b2d34bb6e9c8cfe59eb0) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51587150075) | 0.07 ms | 0.09 ms | 48.0 MB | 94 ms | 64 |
| [`d94cde9`](https://github.com/shoter/SJGRPP/commit/d94cde9afc5781fe2c708317a781f8671d22a6e4) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51488660803) | 0.08 ms | 0.10 ms | 57.9 MB | 98 ms | 64 |
| [`5914cb7`](https://github.com/shoter/SJGRPP/commit/5914cb78cc1fca83ee63cd55b3b22d68a32aa019) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51445596827) | 0.06 ms | 0.07 ms | 57.7 MB | 89 ms | 64 |
| [`f32e372`](https://github.com/shoter/SJGRPP/commit/f32e37205b31a92c8f02240fc3cdea1424c8195a) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51419959318) | 0.08 ms | 0.11 ms | 57.8 MB | 84 ms | 64 |
| [`3b6e5ea`](https://github.com/shoter/SJGRPP/commit/3b6e5ead02c04d6b385663e5e497ff3d3bc0f43a) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51371984009) | 0.08 ms | 0.10 ms | 57.6 MB | 84 ms | 64 |
| [`e788b9f`](https://github.com/shoter/SJGRPP/commit/e788b9f5b097af01c077ecadcb1ae6169c9be451) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51350259777) | 0.09 ms | 0.11 ms | 57.8 MB | 94 ms | 64 |
| [`0e2cbfe`](https://github.com/shoter/SJGRPP/commit/0e2cbfe3519fe6a189341168f494b40699f500c5) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51327706600) | 0.06 ms | 0.07 ms | 48.0 MB | 99 ms | 64 |
| [`e72d2bd`](https://github.com/shoter/SJGRPP/commit/e72d2bded70498dc49df0ffde299d9a6fee46c22) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51308933719) | 0.07 ms | 0.11 ms | 48.1 MB | 85 ms | 64 |
| [`3d99f00`](https://github.com/shoter/SJGRPP/commit/3d99f005414cc5b40f55ed250ab7d0e42318ab16) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51282458703) | 0.09 ms | 0.11 ms | 57.8 MB | 90 ms | 64 |
| [`636ddcf`](https://github.com/shoter/SJGRPP/commit/636ddcf694d2b26499e41e1eb9650f548347c079) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51250443368) | 0.07 ms | 0.08 ms | 48.0 MB | 93 ms | 64 |
| [`0cf163f`](https://github.com/shoter/SJGRPP/commit/0cf163f36282aceab948020c1ce446a6678ff144) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51172787439) | 0.09 ms | 0.11 ms | 47.8 MB | 94 ms | 64 |
| [`6f3f17e`](https://github.com/shoter/SJGRPP/commit/6f3f17ec0795235ce35ff311144368b08e81064b) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51080956528) | 0.07 ms | 0.09 ms | 47.5 MB | 91 ms | 64 |
| [`6e585f4`](https://github.com/shoter/SJGRPP/commit/6e585f486f91dca81b4beb9d5a87f95db249e74d) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51050503152) | 0.09 ms | 0.10 ms | 57.1 MB | 87 ms | 64 |
| [`7f5dd5b`](https://github.com/shoter/SJGRPP/commit/7f5dd5bfad4c1efbc337d2503871c2a6b27861fe) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50961454691) | 0.06 ms | 0.08 ms | 57.6 MB | 93 ms | 64 |
| [`2c64887`](https://github.com/shoter/SJGRPP/commit/2c6488720f5704f5f03a4327ecbda24c797ae3e0) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50908103189) | 0.09 ms | 0.11 ms | 57.4 MB | 87 ms | 64 |
| [`6f06c41`](https://github.com/shoter/SJGRPP/commit/6f06c4156235415377cd4944f21b19a1ff47b0fe) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50793872660) | 0.09 ms | 0.11 ms | 47.6 MB | 99 ms | 64 |
| [`9907fd2`](https://github.com/shoter/SJGRPP/commit/9907fd21d3cdda7a83cbb6229071e2d119c958d3) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50755265752) | 0.09 ms | 0.10 ms | 57.2 MB | 98 ms | 64 |
| [`0bfecfe`](https://github.com/shoter/SJGRPP/commit/0bfecfe9b8a888321d32e98fc4c4281d1cd6ba34) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50708827899) | 0.04 ms | 0.05 ms | 47.6 MB | 88 ms | 64 |
| [`7a2e16c`](https://github.com/shoter/SJGRPP/commit/7a2e16c3d5cc980af784e089a3a55704395ee896) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50699929962) | 0.07 ms | 0.08 ms | 48.0 MB | 94 ms | 64 |
| [`e21931d`](https://github.com/shoter/SJGRPP/commit/e21931daacc92a786afe0c03dca7c7dc494ea203) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50676102095) | 0.10 ms | 0.12 ms | 57.6 MB | 91 ms | 64 |
| [`ff7a9a8`](https://github.com/shoter/SJGRPP/commit/ff7a9a89cfaac9c038dfe964b3a3d36a1fb5908e) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50642606656) | 0.09 ms | 0.11 ms | 57.1 MB | 94 ms | 64 |
| [`3bbdc77`](https://github.com/shoter/SJGRPP/commit/3bbdc779483e471626d3c71ca71d4679579408f6) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50635076718) | 0.07 ms | 0.10 ms | 47.3 MB | 87 ms | 64 |
| [`dbd63fb`](https://github.com/shoter/SJGRPP/commit/dbd63fb7e5acf188ffe7591eaa22528052b5d515) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50617464567) | 0.06 ms | 0.07 ms | 57.0 MB | 88 ms | 64 |
| [`ebdb699`](https://github.com/shoter/SJGRPP/commit/ebdb699ffe90ada57cfa4f280698be1211d58d2e) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50607623387) | 0.09 ms | 0.10 ms | 47.3 MB | 93 ms | 64 |
| [`59a5a42`](https://github.com/shoter/SJGRPP/commit/59a5a4272c396e4b59b5452a95b6c7f65d73d5c6) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50552365124) | 0.07 ms | 0.09 ms | 57.2 MB | 94 ms | 64 |
| [`3ea4f0f`](https://github.com/shoter/SJGRPP/commit/3ea4f0fb67fd15eaf8452367d62ed55974f15f7a) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50536544718) | 0.05 ms | 0.06 ms | 47.6 MB | 90 ms | 64 |

## max-28

| Commit | Date | Result | Game loop avg | Game loop p95 | Server memory max | Command round trip p95 | Vehicles (max) |
|---|---|---|---|---|---|---|---|
| [`f4da792`](https://github.com/shoter/SJGRPP/commit/f4da792edf60a4471330e107c3d59f5a7eef36de) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51867492899) | 0.93 ms | 1.40 ms | 104.2 MB | 1005 ms | 925 |
| [`9add9bf`](https://github.com/shoter/SJGRPP/commit/9add9bf0c01f226a5ec29335e552b0f67d0767bc) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51857430011) | 1.08 ms | 1.66 ms | 105.2 MB | 650 ms | 1,060 |
| [`dc8eedf`](https://github.com/shoter/SJGRPP/commit/dc8eedf3a9297c6c9638674ef94f32c0164bd432) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51726199607) | 0.95 ms | 1.43 ms | 103.9 MB | 958 ms | 898 |
| [`6f58755`](https://github.com/shoter/SJGRPP/commit/6f587559b5cb625835f9827e01118bd1fc35ba5e) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51608184189) | 0.85 ms | 1.39 ms | 96.8 MB | 704 ms | 946 |
| [`99498b0`](https://github.com/shoter/SJGRPP/commit/99498b0fcb4ee79e2140b2d34bb6e9c8cfe59eb0) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51587150075) | 0.96 ms | 1.29 ms | 104.4 MB | 751 ms | 982 |
| [`d94cde9`](https://github.com/shoter/SJGRPP/commit/d94cde9afc5781fe2c708317a781f8671d22a6e4) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51488660803) | 0.90 ms | 1.30 ms | 104.0 MB | 941 ms | 849 |
| [`5914cb7`](https://github.com/shoter/SJGRPP/commit/5914cb78cc1fca83ee63cd55b3b22d68a32aa019) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51445596827) | 0.94 ms | 1.37 ms | 104.0 MB | 1011 ms | 909 |
| [`f32e372`](https://github.com/shoter/SJGRPP/commit/f32e37205b31a92c8f02240fc3cdea1424c8195a) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51419959318) | 1.14 ms | 2.08 ms | 97.5 MB | 602 ms | 1,104 |
| [`3b6e5ea`](https://github.com/shoter/SJGRPP/commit/3b6e5ead02c04d6b385663e5e497ff3d3bc0f43a) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51371984009) | 0.71 ms | 1.01 ms | 96.2 MB | 621 ms | 932 |
| [`e788b9f`](https://github.com/shoter/SJGRPP/commit/e788b9f5b097af01c077ecadcb1ae6169c9be451) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51350259777) | 0.92 ms | 1.25 ms | 103.7 MB | 958 ms | 841 |
| [`0e2cbfe`](https://github.com/shoter/SJGRPP/commit/0e2cbfe3519fe6a189341168f494b40699f500c5) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51327706600) | 0.61 ms | 0.81 ms | 104.1 MB | 786 ms | 970 |
| [`e72d2bd`](https://github.com/shoter/SJGRPP/commit/e72d2bded70498dc49df0ffde299d9a6fee46c22) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51308933719) | 0.69 ms | 1.09 ms | 80.4 MB | 635 ms | 959 |
| [`3d99f00`](https://github.com/shoter/SJGRPP/commit/3d99f005414cc5b40f55ed250ab7d0e42318ab16) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51282458703) | 0.98 ms | 1.48 ms | 104.1 MB | 750 ms | 984 |
| [`636ddcf`](https://github.com/shoter/SJGRPP/commit/636ddcf694d2b26499e41e1eb9650f548347c079) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51250443368) | 0.93 ms | 1.22 ms | 103.8 MB | 770 ms | 841 |
| [`0cf163f`](https://github.com/shoter/SJGRPP/commit/0cf163f36282aceab948020c1ce446a6678ff144) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51172787439) | 0.69 ms | 1.15 ms | 79.9 MB | 828 ms | 951 |
| [`6f3f17e`](https://github.com/shoter/SJGRPP/commit/6f3f17ec0795235ce35ff311144368b08e81064b) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51080956528) | 1.05 ms | 1.60 ms | 103.7 MB | 844 ms | 944 |
| [`6e585f4`](https://github.com/shoter/SJGRPP/commit/6e585f486f91dca81b4beb9d5a87f95db249e74d) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51050503152) | 1.12 ms | 1.91 ms | 104.8 MB | 619 ms | 1,053 |
| [`7f5dd5b`](https://github.com/shoter/SJGRPP/commit/7f5dd5bfad4c1efbc337d2503871c2a6b27861fe) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50961454691) | 0.87 ms | 1.22 ms | 103.8 MB | 896 ms | 858 |
| [`2c64887`](https://github.com/shoter/SJGRPP/commit/2c6488720f5704f5f03a4327ecbda24c797ae3e0) | 2026-12-21 | ❌ [run](https://github.com/shoter/SJGRPP/actions/runs/50908103189) | 1.08 ms | 1.66 ms | 104.8 MB | 678 ms | 1,061 |
| [`6f06c41`](https://github.com/shoter/SJGRPP/commit/6f06c4156235415377cd4944f21b19a1ff47b0fe) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50793872660) | 1.08 ms | 1.72 ms | 96.6 MB | 603 ms | 1,052 |
| [`9907fd2`](https://github.com/shoter/SJGRPP/commit/9907fd21d3cdda7a83cbb6229071e2d119c958d3) | 2026-12-21 | ❌ [run](https://github.com/shoter/SJGRPP/actions/runs/50755265752) | 1.01 ms | 1.37 ms | 103.6 MB | 799 ms | 888 |
| [`0bfecfe`](https://github.com/shoter/SJGRPP/commit/0bfecfe9b8a888321d32e98fc4c4281d1cd6ba34) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50708827899) | 1.10 ms | 1.60 ms | 96.4 MB | 788 ms | 981 |
| [`7a2e16c`](https://github.com/shoter/SJGRPP/commit/7a2e16c3d5cc980af784e089a3a55704395ee896) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50699929962) | 0.97 ms | 1.25 ms | 103.3 MB | 1026 ms | 837 |
| [`e21931d`](https://github.com/shoter/SJGRPP/commit/e21931daacc92a786afe0c03dca7c7dc494ea203) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50676102095) | 0.74 ms | 1.17 ms | 104.5 MB | 639 ms | 1,035 |
| [`ff7a9a8`](https://github.com/shoter/SJGRPP/commit/ff7a9a89cfaac9c038dfe964b3a3d36a1fb5908e) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50642606656) | 1.03 ms | 1.58 ms | 80.1 MB | 800 ms | 992 |
| [`3bbdc77`](https://github.com/shoter/SJGRPP/commit/3bbdc779483e471626d3c71ca71d4679579408f6) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50635076718) | 0.94 ms | 1.38 ms | 96.7 MB | 591 ms | 1,068 |
| [`dbd63fb`](https://github.com/shoter/SJGRPP/commit/dbd63fb7e5acf188ffe7591eaa22528052b5d515) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50617464567) | 0.94 ms | 1.35 ms | 103.7 MB | 768 ms | 930 |
| [`ebdb699`](https://github.com/shoter/SJGRPP/commit/ebdb699ffe90ada57cfa4f280698be1211d58d2e) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50607623387) | 0.83 ms | 1.12 ms | 103.7 MB | 654 ms | 967 |
| [`59a5a42`](https://github.com/shoter/SJGRPP/commit/59a5a4272c396e4b59b5452a95b6c7f65d73d5c6) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50552365124) | 0.89 ms | 1.20 ms | 103.0 MB | 909 ms | 790 |
| [`3ea4f0f`](https://github.com/shoter/SJGRPP/commit/3ea4f0fb67fd15eaf8452367d62ed55974f15f7a) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50536544718) | 0.89 ms | 1.14 ms | 102.6 MB | 934 ms | 788 |

## sharing

| Commit | Date | Result | Game loop avg | Game loop p95 | Server memory max | Command round trip p95 | Vehicles (max) |
|---|---|---|---|---|---|---|---|
| [`f4da792`](https://github.com/shoter/SJGRPP/commit/f4da792edf60a4471330e107c3d59f5a7eef36de) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51867492899) | 0.08 ms | 0.08 ms | 48.0 MB | 92 ms | 59 |
| [`9add9bf`](https://github.com/shoter/SJGRPP/commit/9add9bf0c01f226a5ec29335e552b0f67d0767bc) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51857430011) | 0.06 ms | 0.06 ms | 48.2 MB | 93 ms | 59 |
| [`dc8eedf`](https://github.com/shoter/SJGRPP/commit/dc8eedf3a9297c6c9638674ef94f32c0164bd432) | 2026-12-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51726199607) | 0.05 ms | 0.06 ms | 47.7 MB | 94 ms | 59 |
| [`6f58755`](https://github.com/shoter/SJGRPP/commit/6f587559b5cb625835f9827e01118bd1fc35ba5e) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51608184189) | 0.08 ms | 0.09 ms | 48.2 MB | 84 ms | 59 |
| [`99498b0`](https://github.com/shoter/SJGRPP/commit/99498b0fcb4ee79e2140b2d34bb6e9c8cfe59eb0) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51587150075) | 0.07 ms | 0.09 ms | 48.0 MB | 89 ms | 59 |
| [`d94cde9`](https://github.com/shoter/SJGRPP/commit/d94cde9afc5781fe2c708317a781f8671d22a6e4) | 2026-12-24 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51488660803) | 0.08 ms | 0.09 ms | 48.2 MB | 92 ms | 59 |
| [`5914cb7`](https://github.com/shoter/SJGRPP/commit/5914cb78cc1fca83ee63cd55b3b22d68a32aa019) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51445596827) | 0.08 ms | 0.09 ms | 48.0 MB | 86 ms | 59 |
| [`f32e372`](https://github.com/shoter/SJGRPP/commit/f32e37205b31a92c8f02240fc3cdea1424c8195a) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51419959318) | 0.07 ms | 0.08 ms | 57.5 MB | 91 ms | 59 |
| [`3b6e5ea`](https://github.com/shoter/SJGRPP/commit/3b6e5ead02c04d6b385663e5e497ff3d3bc0f43a) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51371984009) | 0.07 ms | 0.09 ms | 57.9 MB | 100 ms | 59 |
| [`e788b9f`](https://github.com/shoter/SJGRPP/commit/e788b9f5b097af01c077ecadcb1ae6169c9be451) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51350259777) | 0.08 ms | 0.09 ms | 48.4 MB | 91 ms | 59 |
| [`0e2cbfe`](https://github.com/shoter/SJGRPP/commit/0e2cbfe3519fe6a189341168f494b40699f500c5) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51327706600) | 0.06 ms | 0.07 ms | 47.6 MB | 94 ms | 59 |
| [`e72d2bd`](https://github.com/shoter/SJGRPP/commit/e72d2bded70498dc49df0ffde299d9a6fee46c22) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51308933719) | 0.07 ms | 0.08 ms | 48.0 MB | 89 ms | 59 |
| [`3d99f00`](https://github.com/shoter/SJGRPP/commit/3d99f005414cc5b40f55ed250ab7d0e42318ab16) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51282458703) | 0.07 ms | 0.08 ms | 48.0 MB | 90 ms | 59 |
| [`636ddcf`](https://github.com/shoter/SJGRPP/commit/636ddcf694d2b26499e41e1eb9650f548347c079) | 2026-12-23 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51250443368) | 0.08 ms | 0.10 ms | 55.7 MB | 92 ms | 59 |
| [`0cf163f`](https://github.com/shoter/SJGRPP/commit/0cf163f36282aceab948020c1ce446a6678ff144) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51172787439) | 0.06 ms | 0.07 ms | 47.9 MB | 93 ms | 59 |
| [`6f3f17e`](https://github.com/shoter/SJGRPP/commit/6f3f17ec0795235ce35ff311144368b08e81064b) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51080956528) | 0.09 ms | 0.11 ms | 57.5 MB | 94 ms | 59 |
| [`6e585f4`](https://github.com/shoter/SJGRPP/commit/6e585f486f91dca81b4beb9d5a87f95db249e74d) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/51050503152) | 0.08 ms | 0.09 ms | 47.4 MB | 91 ms | 59 |
| [`7f5dd5b`](https://github.com/shoter/SJGRPP/commit/7f5dd5bfad4c1efbc337d2503871c2a6b27861fe) | 2026-12-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50961454691) | 0.09 ms | 0.10 ms | 47.5 MB | 84 ms | 59 |
| [`2c64887`](https://github.com/shoter/SJGRPP/commit/2c6488720f5704f5f03a4327ecbda24c797ae3e0) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50908103189) | 0.07 ms | 0.08 ms | 47.8 MB | 98 ms | 59 |
| [`6f06c41`](https://github.com/shoter/SJGRPP/commit/6f06c4156235415377cd4944f21b19a1ff47b0fe) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50793872660) | 0.06 ms | 0.07 ms | 47.8 MB | 94 ms | 59 |
| [`9907fd2`](https://github.com/shoter/SJGRPP/commit/9907fd21d3cdda7a83cbb6229071e2d119c958d3) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50755265752) | 0.08 ms | 0.10 ms | 47.5 MB | 95 ms | 59 |
| [`0bfecfe`](https://github.com/shoter/SJGRPP/commit/0bfecfe9b8a888321d32e98fc4c4281d1cd6ba34) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50708827899) | 0.07 ms | 0.08 ms | 47.5 MB | 83 ms | 59 |
| [`7a2e16c`](https://github.com/shoter/SJGRPP/commit/7a2e16c3d5cc980af784e089a3a55704395ee896) | 2026-12-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50699929962) | 0.07 ms | 0.09 ms | 55.4 MB | 88 ms | 59 |
| [`e21931d`](https://github.com/shoter/SJGRPP/commit/e21931daacc92a786afe0c03dca7c7dc494ea203) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50676102095) | 0.09 ms | 0.10 ms | 47.6 MB | 94 ms | 59 |
| [`ff7a9a8`](https://github.com/shoter/SJGRPP/commit/ff7a9a89cfaac9c038dfe964b3a3d36a1fb5908e) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50642606656) | 0.09 ms | 0.10 ms | 47.7 MB | 91 ms | 59 |
| [`3bbdc77`](https://github.com/shoter/SJGRPP/commit/3bbdc779483e471626d3c71ca71d4679579408f6) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50635076718) | 0.07 ms | 0.11 ms | 47.9 MB | 88 ms | 59 |
| [`dbd63fb`](https://github.com/shoter/SJGRPP/commit/dbd63fb7e5acf188ffe7591eaa22528052b5d515) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50617464567) | 0.08 ms | 0.10 ms | 47.5 MB | 117 ms | 59 |
| [`ebdb699`](https://github.com/shoter/SJGRPP/commit/ebdb699ffe90ada57cfa4f280698be1211d58d2e) | 2026-12-20 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50607623387) | 0.07 ms | 0.08 ms | 47.7 MB | 94 ms | 59 |
| [`59a5a42`](https://github.com/shoter/SJGRPP/commit/59a5a4272c396e4b59b5452a95b6c7f65d73d5c6) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50552365124) | 0.07 ms | 0.08 ms | 47.6 MB | 91 ms | 59 |
| [`3ea4f0f`](https://github.com/shoter/SJGRPP/commit/3ea4f0fb67fd15eaf8452367d62ed55974f15f7a) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50536544718) | 0.05 ms | 0.06 ms | 46.9 MB | 88 ms | 59 |
