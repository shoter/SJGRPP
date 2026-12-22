# Full test performance on main

Written by the *Performance history* workflow after every full test run on `main` (`utils/debug_harness/perf_history.py`). Raw data: [history.json](history.json).

![Game loop avg](charts/game_loop_ms_avg.svg)

![Game loop p95](charts/game_loop_ms_p95.svg)

![Server memory max](charts/server_mem_mb_max.svg)

![Command round trip p95](charts/command_ms_p95.svg)

## quick

| Commit | Date | Result | Game loop avg | Game loop p95 | Server memory max | Command round trip p95 | Vehicles (max) |
|---|---|---|---|---|---|---|---|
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
| [`ef0793b`](https://github.com/shoter/SJGRPP/commit/ef0793b6e1a25ad738c03d089a90a72fd7086163) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50530890832) | 0.08 ms | 0.10 ms | 47.4 MB | 88 ms | 46 |
| [`3f15676`](https://github.com/shoter/SJGRPP/commit/3f15676cbb4f5073ecf673a7a26fdd8b7a795634) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50415858605) | 0.07 ms | 0.09 ms | 47.2 MB | 83 ms | 46 |
| [`c51ef11`](https://github.com/shoter/SJGRPP/commit/c51ef1131a3ed2857b9fa693dacb5689a0262942) | 2026-12-18 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50354144610) | 0.07 ms | 0.09 ms | 47.2 MB | 87 ms | 46 |
| [`a99e919`](https://github.com/shoter/SJGRPP/commit/a99e919a76412eee6a775b4d80c97b9fa42b9178) | 2026-12-17 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50040790279) | 0.08 ms | 0.09 ms | 47.5 MB | 91 ms | 46 |
| [`894e5f6`](https://github.com/shoter/SJGRPP/commit/894e5f6f6dca80b680e1170ebcb74593fd895775) | 2026-12-16 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/49886299139) | 0.07 ms | 0.09 ms | 56.8 MB | 84 ms | 46 |
| [`5541a0f`](https://github.com/shoter/SJGRPP/commit/5541a0f00b8e8a2c2eb72eef25bdf9083b0f6f32) | 2026-12-16 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/49696462290) | 0.07 ms | 0.08 ms | 56.8 MB | 93 ms | 46 |
| [`95f3c1a`](https://github.com/shoter/SJGRPP/commit/95f3c1a7a5075c554c73e4293b8d71e986368d4b) | 2026-12-10 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/48622692022) | 0.11 ms | 0.12 ms | 46.5 MB | 88 ms | 46 |
| [`db71ead`](https://github.com/shoter/SJGRPP/commit/db71eada31df1322b809941133c1f8a023d22196) | 2026-12-09 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/48384429646) | 0.10 ms | 0.11 ms | 56.1 MB | 100 ms | 46 |
| [`e05e41c`](https://github.com/shoter/SJGRPP/commit/e05e41c462564b2bc1d62459ca4aac8434051e1c) | 2026-11-12 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/43135289243) | 0.09 ms | 0.12 ms | 53.3 MB | 88 ms | 46 |
| [`6827552`](https://github.com/shoter/SJGRPP/commit/6827552f4b8e1ae015b348979547135d682b929c) | 2026-10-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/40210794210) | 0.09 ms | 0.11 ms | 57.4 MB | 117 ms | 46 |
| [`3f24a57`](https://github.com/shoter/SJGRPP/commit/3f24a57fed0691789c9be039323f5af238ec27a0) | 2026-10-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/40210327308) | 0.09 ms | 0.11 ms | 57.5 MB | 89 ms | 46 |
| [`f24ebf9`](https://github.com/shoter/SJGRPP/commit/f24ebf9a410488c73747834fc9c05659fba8f4cf) | 2026-10-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39759192761) | 0.07 ms | 0.11 ms | 57.5 MB | 84 ms | 46 |
| [`f7e1f44`](https://github.com/shoter/SJGRPP/commit/f7e1f449ebbfc33ae8bf0d4c459bc5a1585ca1b4) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39694857174) | 0.10 ms | 0.12 ms | 53.5 MB | 91 ms | 46 |
| [`087013d`](https://github.com/shoter/SJGRPP/commit/087013d5130731808e8a0a7068fd7bac17071e25) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39641639863) | 0.09 ms | 0.11 ms | 53.4 MB | 94 ms | 46 |
| [`475a320`](https://github.com/shoter/SJGRPP/commit/475a320be9fa824f19abb15f96cec790bcb4ee81) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39585903214) | 0.11 ms | 0.13 ms | 52.0 MB | 88 ms | 40 |
| [`6926091`](https://github.com/shoter/SJGRPP/commit/69260912eee77f47ee0467606da79344e8d0e8fc) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39573199057) | 0.06 ms | 0.08 ms | 52.2 MB | 95 ms | 40 |

## normal

| Commit | Date | Result | Game loop avg | Game loop p95 | Server memory max | Command round trip p95 | Vehicles (max) |
|---|---|---|---|---|---|---|---|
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
| [`ef0793b`](https://github.com/shoter/SJGRPP/commit/ef0793b6e1a25ad738c03d089a90a72fd7086163) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50530890832) | 0.04 ms | 0.07 ms | 47.2 MB | 84 ms | 64 |
| [`3f15676`](https://github.com/shoter/SJGRPP/commit/3f15676cbb4f5073ecf673a7a26fdd8b7a795634) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50415858605) | 0.05 ms | 0.06 ms | 56.8 MB | 90 ms | 64 |
| [`c51ef11`](https://github.com/shoter/SJGRPP/commit/c51ef1131a3ed2857b9fa693dacb5689a0262942) | 2026-12-18 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50354144610) | 0.07 ms | 0.09 ms | 56.6 MB | 96 ms | 64 |
| [`a99e919`](https://github.com/shoter/SJGRPP/commit/a99e919a76412eee6a775b4d80c97b9fa42b9178) | 2026-12-17 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50040790279) | 0.08 ms | 0.11 ms | 47.3 MB | 87 ms | 64 |
| [`894e5f6`](https://github.com/shoter/SJGRPP/commit/894e5f6f6dca80b680e1170ebcb74593fd895775) | 2026-12-16 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/49886299139) | 0.08 ms | 0.09 ms | 56.6 MB | 92 ms | 64 |
| [`5541a0f`](https://github.com/shoter/SJGRPP/commit/5541a0f00b8e8a2c2eb72eef25bdf9083b0f6f32) | 2026-12-16 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/49696462290) | 0.07 ms | 0.08 ms | 57.1 MB | 99 ms | 64 |
| [`95f3c1a`](https://github.com/shoter/SJGRPP/commit/95f3c1a7a5075c554c73e4293b8d71e986368d4b) | 2026-12-10 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/48622692022) | 0.05 ms | 0.07 ms | 46.7 MB | 84 ms | 64 |
| [`db71ead`](https://github.com/shoter/SJGRPP/commit/db71eada31df1322b809941133c1f8a023d22196) | 2026-12-09 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/48384429646) | 0.07 ms | 0.11 ms | 56.4 MB | 90 ms | 64 |
| [`e05e41c`](https://github.com/shoter/SJGRPP/commit/e05e41c462564b2bc1d62459ca4aac8434051e1c) | 2026-11-12 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/43135289243) | 0.07 ms | 0.09 ms | 53.3 MB | 93 ms | 64 |
| [`6827552`](https://github.com/shoter/SJGRPP/commit/6827552f4b8e1ae015b348979547135d682b929c) | 2026-10-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/40210794210) | 0.07 ms | 0.09 ms | 57.4 MB | 88 ms | 64 |
| [`3f24a57`](https://github.com/shoter/SJGRPP/commit/3f24a57fed0691789c9be039323f5af238ec27a0) | 2026-10-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/40210327308) | 0.09 ms | 0.11 ms | 54.0 MB | 88 ms | 64 |
| [`f24ebf9`](https://github.com/shoter/SJGRPP/commit/f24ebf9a410488c73747834fc9c05659fba8f4cf) | 2026-10-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39759192761) | 0.10 ms | 0.12 ms | 54.7 MB | 98 ms | 64 |
| [`f7e1f44`](https://github.com/shoter/SJGRPP/commit/f7e1f449ebbfc33ae8bf0d4c459bc5a1585ca1b4) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39694857174) | 0.06 ms | 0.08 ms | 53.4 MB | 91 ms | 64 |
| [`087013d`](https://github.com/shoter/SJGRPP/commit/087013d5130731808e8a0a7068fd7bac17071e25) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39641639863) | 0.10 ms | 0.13 ms | 57.6 MB | 93 ms | 64 |
| [`475a320`](https://github.com/shoter/SJGRPP/commit/475a320be9fa824f19abb15f96cec790bcb4ee81) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39585903214) | 0.06 ms | 0.08 ms | 55.2 MB | 94 ms | 58 |
| [`6926091`](https://github.com/shoter/SJGRPP/commit/69260912eee77f47ee0467606da79344e8d0e8fc) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39573199057) | 0.07 ms | 0.09 ms | 52.3 MB | 88 ms | 58 |

## max-28

| Commit | Date | Result | Game loop avg | Game loop p95 | Server memory max | Command round trip p95 | Vehicles (max) |
|---|---|---|---|---|---|---|---|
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
| [`ef0793b`](https://github.com/shoter/SJGRPP/commit/ef0793b6e1a25ad738c03d089a90a72fd7086163) | 2026-12-19 | ❌ [run](https://github.com/shoter/SJGRPP/actions/runs/50530890832) | 0.85 ms | 1.23 ms | 104.0 MB | 698 ms | 977 |
| [`3f15676`](https://github.com/shoter/SJGRPP/commit/3f15676cbb4f5073ecf673a7a26fdd8b7a795634) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50415858605) | 1.01 ms | 1.45 ms | 103.7 MB | 790 ms | 933 |
| [`c51ef11`](https://github.com/shoter/SJGRPP/commit/c51ef1131a3ed2857b9fa693dacb5689a0262942) | 2026-12-18 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50354144610) | 0.85 ms | 1.32 ms | 80.3 MB | 670 ms | 997 |
| [`a99e919`](https://github.com/shoter/SJGRPP/commit/a99e919a76412eee6a775b4d80c97b9fa42b9178) | 2026-12-17 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50040790279) | 0.84 ms | 1.19 ms | 102.7 MB | 972 ms | 841 |
| [`894e5f6`](https://github.com/shoter/SJGRPP/commit/894e5f6f6dca80b680e1170ebcb74593fd895775) | 2026-12-16 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/49886299139) | 1.00 ms | 1.36 ms | 102.8 MB | 993 ms | 862 |
| [`5541a0f`](https://github.com/shoter/SJGRPP/commit/5541a0f00b8e8a2c2eb72eef25bdf9083b0f6f32) | 2026-12-16 | ❌ [run](https://github.com/shoter/SJGRPP/actions/runs/49696462290) | 0.98 ms | 1.35 ms | 103.3 MB | 783 ms | 918 |
| [`95f3c1a`](https://github.com/shoter/SJGRPP/commit/95f3c1a7a5075c554c73e4293b8d71e986368d4b) | 2026-12-10 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/48622692022) | 1.05 ms | 1.41 ms | 78.9 MB | 996 ms | 856 |
| [`db71ead`](https://github.com/shoter/SJGRPP/commit/db71eada31df1322b809941133c1f8a023d22196) | 2026-12-09 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/48384429646) | 1.04 ms | 1.46 ms | 96.9 MB | 608 ms | 1,074 |
| [`e05e41c`](https://github.com/shoter/SJGRPP/commit/e05e41c462564b2bc1d62459ca4aac8434051e1c) | 2026-11-12 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/43135289243) | 0.94 ms | 1.21 ms | 76.4 MB | 1027 ms | 852 |
| [`6827552`](https://github.com/shoter/SJGRPP/commit/6827552f4b8e1ae015b348979547135d682b929c) | 2026-10-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/40210794210) | 0.96 ms | 1.34 ms | 100.4 MB | 734 ms | 916 |
| [`3f24a57`](https://github.com/shoter/SJGRPP/commit/3f24a57fed0691789c9be039323f5af238ec27a0) | 2026-10-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/40210327308) | 0.98 ms | 1.45 ms | 100.1 MB | 967 ms | 881 |
| [`f24ebf9`](https://github.com/shoter/SJGRPP/commit/f24ebf9a410488c73747834fc9c05659fba8f4cf) | 2026-10-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39759192761) | 0.97 ms | 1.28 ms | 100.4 MB | 986 ms | 923 |
| [`f7e1f44`](https://github.com/shoter/SJGRPP/commit/f7e1f449ebbfc33ae8bf0d4c459bc5a1585ca1b4) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39694857174) | 0.95 ms | 1.39 ms | 100.2 MB | 983 ms | 874 |
| [`087013d`](https://github.com/shoter/SJGRPP/commit/087013d5130731808e8a0a7068fd7bac17071e25) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39641639863) | 0.89 ms | 1.33 ms | 76.6 MB | 1002 ms | 862 |
| [`475a320`](https://github.com/shoter/SJGRPP/commit/475a320be9fa824f19abb15f96cec790bcb4ee81) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39585903214) | 0.86 ms | 1.25 ms | 99.9 MB | 1000 ms | 876 |
| [`6926091`](https://github.com/shoter/SJGRPP/commit/69260912eee77f47ee0467606da79344e8d0e8fc) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39573199057) | 1.15 ms | 2.20 ms | 102.6 MB | 613 ms | 1,190 |

## sharing

| Commit | Date | Result | Game loop avg | Game loop p95 | Server memory max | Command round trip p95 | Vehicles (max) |
|---|---|---|---|---|---|---|---|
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
| [`ef0793b`](https://github.com/shoter/SJGRPP/commit/ef0793b6e1a25ad738c03d089a90a72fd7086163) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50530890832) | 0.05 ms | 0.07 ms | 47.4 MB | 85 ms | 59 |
| [`3f15676`](https://github.com/shoter/SJGRPP/commit/3f15676cbb4f5073ecf673a7a26fdd8b7a795634) | 2026-12-19 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50415858605) | 0.06 ms | 0.07 ms | 47.6 MB | 89 ms | 59 |
| [`c51ef11`](https://github.com/shoter/SJGRPP/commit/c51ef1131a3ed2857b9fa693dacb5689a0262942) | 2026-12-18 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50354144610) | 0.09 ms | 0.10 ms | 47.6 MB | 85 ms | 59 |
| [`a99e919`](https://github.com/shoter/SJGRPP/commit/a99e919a76412eee6a775b4d80c97b9fa42b9178) | 2026-12-17 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/50040790279) | 0.09 ms | 0.11 ms | 47.4 MB | 88 ms | 59 |
| [`894e5f6`](https://github.com/shoter/SJGRPP/commit/894e5f6f6dca80b680e1170ebcb74593fd895775) | 2026-12-16 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/49886299139) | 0.11 ms | 0.13 ms | 55.1 MB | 98 ms | 59 |
| [`5541a0f`](https://github.com/shoter/SJGRPP/commit/5541a0f00b8e8a2c2eb72eef25bdf9083b0f6f32) | 2026-12-16 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/49696462290) | 0.06 ms | 0.07 ms | 56.7 MB | 88 ms | 59 |
| [`95f3c1a`](https://github.com/shoter/SJGRPP/commit/95f3c1a7a5075c554c73e4293b8d71e986368d4b) | 2026-12-10 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/48622692022) | 0.06 ms | 0.07 ms | 55.0 MB | 92 ms | 59 |
| [`db71ead`](https://github.com/shoter/SJGRPP/commit/db71eada31df1322b809941133c1f8a023d22196) | 2026-12-09 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/48384429646) | 0.07 ms | 0.08 ms | 56.2 MB | 95 ms | 59 |
| [`e05e41c`](https://github.com/shoter/SJGRPP/commit/e05e41c462564b2bc1d62459ca4aac8434051e1c) | 2026-11-12 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/43135289243) | 0.08 ms | 0.09 ms | 53.4 MB | 95 ms | 59 |
| [`6827552`](https://github.com/shoter/SJGRPP/commit/6827552f4b8e1ae015b348979547135d682b929c) | 2026-10-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/40210794210) | 0.05 ms | 0.06 ms | 57.5 MB | 88 ms | 59 |
| [`3f24a57`](https://github.com/shoter/SJGRPP/commit/3f24a57fed0691789c9be039323f5af238ec27a0) | 2026-10-25 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/40210327308) | 0.09 ms | 0.11 ms | 57.6 MB | 92 ms | 59 |
| [`f24ebf9`](https://github.com/shoter/SJGRPP/commit/f24ebf9a410488c73747834fc9c05659fba8f4cf) | 2026-10-22 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39759192761) | 0.07 ms | 0.09 ms | 57.3 MB | 99 ms | 59 |
| [`f7e1f44`](https://github.com/shoter/SJGRPP/commit/f7e1f449ebbfc33ae8bf0d4c459bc5a1585ca1b4) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39694857174) | 0.08 ms | 0.09 ms | 53.4 MB | 93 ms | 59 |
| [`087013d`](https://github.com/shoter/SJGRPP/commit/087013d5130731808e8a0a7068fd7bac17071e25) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39641639863) | 0.07 ms | 0.08 ms | 57.5 MB | 92 ms | 59 |
| [`475a320`](https://github.com/shoter/SJGRPP/commit/475a320be9fa824f19abb15f96cec790bcb4ee81) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39585903214) | 0.06 ms | 0.06 ms | 55.4 MB | 93 ms | 53 |
| [`6926091`](https://github.com/shoter/SJGRPP/commit/69260912eee77f47ee0467606da79344e8d0e8fc) | 2026-10-21 | ✅ [run](https://github.com/shoter/SJGRPP/actions/runs/39573199057) | 0.07 ms | 0.11 ms | 52.3 MB | 93 ms | 53 |
