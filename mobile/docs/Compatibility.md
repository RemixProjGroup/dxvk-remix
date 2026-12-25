# Devices for Remix Plus Mobile

Last checked: December 25, 2026.

Remix Plus Mobile needs a graphics chip (GPU) with hardware ray tracing. The lists follow the chip makers' specifications and other people's tests.
The app checks the phone it runs on, and its result counts more than this page.

## Seen running

| Device | Chip | GPU | Result |
|---|---|---|---|
| Xiaomi Poco F7 Pro | Snapdragon 8 Gen 3 | Adreno 750 | Version 0.2 ray traced an OpenGL ES game, with errors in the picture: speckled clouds and missing parts. |

This is a result from one tester. The devices below have not been tried with a game yet.

## Best evidence

| Device | Chip | GPU | Why |
|---|---|---|---|
| Galaxy S24 FE, all regions | Exynos 2400e | Xclipse 940 | This GPU ran Vulkan ray query demos in a published study [1], and the phone does well in a ray tracing benchmark [2]. |
| Galaxy S25 FE, all regions | Exynos 2400 | Xclipse 940 | The same GPU [3]. |
| Galaxy S24 and S24+, outside North America and parts of Asia | Exynos 2400 | Xclipse 940 | The same GPU [3]. |

## Should work

These GPUs have hardware ray tracing, but there is less proof that the part this app uses works well.

| Device | Chip | GPU |
|---|---|---|
| Galaxy S23, S23+, S23 Ultra | Snapdragon 8 Gen 2 | Adreno 740 |
| Galaxy S24 and S24+ (US), S24 Ultra | Snapdragon 8 Gen 3 | Adreno 750 |
| Galaxy S25, S25+, S25 Ultra, S25 Edge | Snapdragon 8 Elite | Adreno 830, see the warning below |
| Galaxy S26 and S26+ (US), S26 Ultra | Snapdragon 8 Elite Gen 5 | Adreno 840 |
| Galaxy S22 series and S23 FE, only the Exynos models (not sold in the US) | Exynos 2200 | Xclipse 920 |
| Galaxy Tab S10+ and S10 Ultra | Dimensity 9300+ | Immortalis-G720 |
| Retroid Pocket 6 (handheld) | Snapdragon 8 Gen 2 | Adreno 740 |
| AYN Odin 2 and Odin 2 Portal (handhelds) | Snapdragon 8 Gen 2 | Adreno 740 |

**Adreno 830:** the study [1] reported in 2025 that this GPU claimed ray query support but could not run its demos. A later driver may have fixed that.

Other phones with one of these chips should be the same:

- Snapdragon 8 Gen 2, 8 Gen 3, 8s Gen 3, 8s Gen 4, 8 Elite, 8 Elite Gen 5 [4]
- Dimensity 9200, 9300, 9400. Arm says that every Immortalis GPU can ray trace [5].
- Exynos 2200, 2400, 2400e

## Will not work

| Device | Chip | Why |
|---|---|---|
| Pixel 8, 9, 10 and 11 | Tensor G3 to G6 | No hardware ray tracing in the G3, G5 and G6 [6]. The G4 has the same type of GPU as the G3. |
| Galaxy S22 series (US) and S23 FE (US) | Snapdragon 8 Gen 1 | Its GPU is older than Snapdragon's first with ray tracing. |
| Galaxy A55, A56, A57 and Tab S10 FE | Exynos 1480, 1580, 1680 | No ray tracing hardware [7]. |
| Phones with a Snapdragon 7+ Gen 3 | Snapdragon 7+ Gen 3 | Qualcomm left ray tracing out [8]. |
| Phones with a PowerVR GE8320, such as the Galaxy A03s | Helio P22, P35, G35, G37 | Confirmed by this app: no Vulkan 1.2 and no ray tracing. |

## Not clear

- **Dimensity 8300, 8400 and 8500:** ray tracing is optional in their Mali GPUs, and sources disagree. Check with the app.
- **Galaxy S26 FE, Exynos 2500 and Exynos 2600 phones:** newer GPUs of the kind that worked, but no test of this feature was found.

## Which games

The device is half of it. The game has to draw with OpenGL ES, and it has to accept being changed.

- **Games that draw with Vulkan do not change.** Unity picks Vulkan first since version 2021.2. The app asks Unity games for OpenGL ES, but a game can be built without it.
- **Games with Google Play's automatic protection cannot run.** They show "Get this game from Play". The app blocks them since version 0.3.
- **PC games in Winlator, GameHub or similar apps do not change.** Those apps draw with Vulkan.

## Before you buy

Install `RemixPlusMobile.apk` on the device, or buy where you can return it. The line under the app's title says whether the GPU has what is needed, and names what is missing.

## Sources

1. [Ray Tracing with Bindless Vulkan on Mobile Devices, a Case Study](https://dl.acm.org/doi/10.1145/3721239.3734103)
2. [GSMArena: Galaxy S24 FE benchmarks](https://www.gsmarena.com/samsung_galaxy_s24_febenchmark_tests_are_in-news-64752.php)
3. [Samsung chips by model and region](https://droid-deck.com/devices/samsung-galaxy/), [Galaxy S24 on Wikipedia](https://en.wikipedia.org/wiki/Samsung_Galaxy_S24)
4. Qualcomm: [8s Gen 3](https://docs.qualcomm.com/bundle/publicresource/87-73942-1_REV_C_Snapdragon_8s_Gen_3_Mobile_Platform_Product_Brief.pdf), [8s Gen 4](https://www.qualcomm.com/smartphones/products/8-series/snapdragon-8s-gen-4-mobile-platform), [8 Elite Gen 5](https://www.qualcomm.com/content/dam/qcomm-martech/dm-assets/documents/Snapdragon-8-Elite-Gen-5-product-brief.pdf). Others: [Android Authority](https://www.androidauthority.com/snapdragon-8-elite-deep-dive-3491526/)
5. [Arm: Vulkan API best practices](https://developer.arm.com/mobile-graphics-and-gaming/vulkan-api-best-practices-on-arm-gpus)
6. Android Authority: [Tensor G3](https://www.androidauthority.com/google-tensor-g3-explained-3324692/), [G5](https://www.androidauthority.com/google-tensor-g5-3583168/), [G6](https://www.androidauthority.com/tensor-g6-benchmarks-tests-3699714/)
7. [RADV for Samsung Xclipse](https://github.com/sepuro/radv-xclipse), [its release notes](https://github.com/JimVulkan/radv-xclipse/releases/tag/v1.9.5)
8. [SoyaCincau: Snapdragon 7+ Gen 3](https://soyacincau.com/2024/03/24/qualcomm-snapdragon-7-plus-gen-3-official-launch-specs/)
