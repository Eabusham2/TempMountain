# TempMountain

See which temperatures your CPU actually spends its time at.

The bottom axis runs from cool to hot. Whatever temperature the CPU is at right now, the line rises
at that spot. Leave it running and you get a mountain: tall where the CPU spends most of its time,
flat where it never goes. Not just temperature, either: watts, usage, clock speed, fans and more.

![TempMountain showing CPU package temperature, with peaks near 40, 47, 67 and 89 °C](docs/temperature.png)

![The same graph for CPU power, in watts](docs/wattage.png)

*Both pictures use the app's built-in simulated data.*

## Get it

1. From the [latest release](https://github.com/Eabusham2/TempMountain/releases/latest), download either:
   - **setup.exe** to install it, with a Start menu shortcut, or
   - **portable.exe**, a single small file that runs from anywhere.

   Both need Windows 10 (1809 or later) or 11, 64-bit.
2. Open it. Windows may say it doesn't know the publisher, because the app isn't signed. Choose
   **More info**, then **Run anyway**.
3. The first time, press **Install PawnIO** in the window. This is the free, signed driver that
   lets programs read the CPU's own sensors. The graph starts by itself once it's installed.

With [Scoop](https://scoop.sh):

```
scoop bucket add eabusham2 https://github.com/Eabusham2/scoop-bucket
scoop install eabusham2/tempmountain
```

## Use it

- **Watch something else:** press the settings button and pick any sensor, such as CPU Package watts.
- **Make more graphs:** press **+**. Each graph is its own window, with its own sensor, name and colour.
- **Read exact values:** point at the mountain.
- **Everything else** is in the right-click menu: start over (and undo it), pause, copy or save a
  picture, export a table, keep a window on top.

Turn on **Keep this graph's data after closing** in the settings to build one mountain over days.

## What it can read

| Source | Sensors | Speed |
| --- | --- | --- |
| Intel Core and AMD Ryzen CPUs, through PawnIO | Package, core and hottest-core temperature; package and core watts | up to 1,000 per second |
| NVIDIA and AMD graphics cards | Temperature, watts, usage, clocks, memory | as fast as the graphics driver updates |
| Windows | CPU usage, memory, clock speed, energy meters, thermal zones | up to 20 per second |
| [HWiNFO](https://www.hwinfo.com), while it runs with *Shared Memory Support* on | Everything it shows, including fans and voltages | as fast as HWiNFO updates |

The list only shows what your PC has.

## Good to know

- Time is what counts, not the number of readings, so the shape is right even if the speed varies.
  Time while the PC sleeps is left out.
- 1,000 readings a second can keep a CPU core slightly more awake than usual. If you want to
  measure deep idle, choose a lower **Speed** in the settings.
- It needs administrator rights because the CPU sensors do. It only reads; it never changes
  anything on your hardware, and it doesn't go online.
- Settings are in `%APPDATA%\TempMountain` and stay when you uninstall. Delete that folder to remove
  them too. PawnIO has its own entry in Windows' installed apps.
- **Not yet confirmed on real hardware:** the Intel, AMD, NVIDIA and AMD graphics readings were
  written from documentation and tested with calculated values. If a number doesn't match another
  monitoring tool, please [open an issue](https://github.com/Eabusham2/TempMountain/issues).

## Build it

You need Visual Studio 2022 with C++ and CMake.

```
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
```

To try it without real sensors, run `TempMountain.exe --demo --prefill 40`.

## Licence

MIT. The two PawnIO modules inside are LGPL-2.1; see [THIRD-PARTY.txt](THIRD-PARTY.txt).
