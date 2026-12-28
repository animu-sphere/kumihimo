# Images

## Logo

[docs/assets/logo](logo/) holds the Kumihimo mark. Kumihimo (組紐) is the Japanese craft of braiding threads into cords, and the mark is a braid too: three equal loops, 60° apart, woven as Borromean rings. Along each loop the crossings alternate over and under. No two loops are linked, yet the three cannot come apart.

| File | Use |
| --- | --- |
| [kumihimo-mark.svg](logo/kumihimo-mark.svg), [kumihimo-mark.png](logo/kumihimo-mark.png) | The mark on a transparent background |
| [kumihimo-mark-mono.svg](logo/kumihimo-mark-mono.svg) | The mark in the text color around it (`currentColor`), which [Kumihimo's own SVG icons](../guides/vector-image.md#supported-svg) can show: they take no gradients. The [UI Kit](../guides/ui-kit.md) shows it in the accent color |
| [kumihimo-icon.svg](logo/kumihimo-icon.svg), [kumihimo-icon.png](logo/kumihimo-icon.png) | The mark on a dark rounded tile |
| [kumihimo.ico](logo/kumihimo.ico) | The tile at 16 to 256 pixels, with thinner cords at 32 and below |
| [social-preview.png](logo/social-preview.png) | The card GitHub shows for a shared link, 1280 × 640 |

[render.py](logo/render.py) writes the PNG and ICO files from [kumihimo_icon.slang](logo/kumihimo_icon.slang), which it compiles for the CPU, and [make_svg.py](logo/make_svg.py) writes the same geometry as SVG. A change to the shape or the colors belongs in both. The first needs Windows, Pillow, a C++ compiler and `slangc` on `PATH`.

The social preview is a screenshot of [social-preview.html](logo/social-preview.html), which uses the repository's [Inter](../../third_party/fonts/README.md) and, for 組紐, the Yu Mincho Demibold that Windows installs. A repository administrator uploads the PNG under Settings > General > Social preview. To write it again with Microsoft Edge, from the repository root:

```powershell
& "${env:ProgramFiles(x86)}\Microsoft\Edge\Application\msedge.exe" --headless --disable-lcd-text --allow-file-access-from-files `
    --user-data-dir="$env:TEMP\kumihimo-preview" --force-device-scale-factor=1 --window-size=1280,640 `
    --screenshot="$PWD\docs\assets\logo\social-preview.png" "file:///$PWD/docs/assets/logo/social-preview.html"
```

## README screenshots

Each is the output of a real run on 2026-12-28, at v0.11.5 or shortly after. Take them again after a large change of the look.

| File | Source |
| --- | --- |
| [kumi-usd.png](readme/kumi-usd.png) | [KumiUSD's own screenshot](https://github.com/animu-sphere/kumi-usd/tree/0812b58/docs/images), resized to 1440 × 810. The [third-party notices](../../THIRD_PARTY_NOTICES.md#readme-screenshot) credit the scene |
| [vulkan-menu.png](readme/vulkan-menu.png) | `vulkan-menu-performance-2.ppm` of `kumihimo_vulkan_menu --performance-smoke`, on an NVIDIA RTX A5000 |
| [ui-kit.png](readme/ui-kit.png) | The top of `kumihimo_ui_kit --snapshot dark`, from the CPU renderer |
| [inspector.png](readme/inspector.png) | `kumihimo_inspector_hierarchy --snapshot performance`, from the CPU renderer; its times come from a fixed clock step and measure nothing |
