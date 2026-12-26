# Performance log

`--perf` writes down where the time of every frame goes, to find out what makes the game slow on a machine. Nothing is
measured without it.

```
./deadspace --perf --verbose
```

| | |
|---|---|
| `deadspace.log` | A report every 5 seconds, every hitch, and the results of the test of the settings |
| `deadspace.log.frames.csv` | One line per frame |
| `F2` | Puts a numbered mark in the log, with a report up to there |
| `F3` | Tests the graphics settings one by one, about 2 minutes. `F3` again stops it |

## The test of the settings (F3)

Load a save, go to a place that is slow, make sure nothing can attack, press `F3` and leave the controls alone until the
text at the bottom says it is done. It goes through 30 combinations, with VSync and the frame rate limit off, and then puts
your settings back. Some of them look wrong on purpose. Nothing is saved.

"The old way" is how it was up to v1.4.1, to see what the changes since then bring: every shadow drawn right after its
mesh, and all lights looked at for every pixel. "With lists" is another way to skip lights, slower on desktop GPUs.

Next to the ordinary settings it tries things that tell causes apart:

| Step | If it is much faster than the one above it |
|---|---|
| Three picture layers written (against all effects off) | Writing the layers the lighting needs is slow: memory bandwidth |
| Vignette only | The full-screen copies and the final pass are slow, whatever the effect |
| Shadows, not drawn into the shadow map | Drawing the shadow map is slow |
| Shadows, drawn but not looked up | The 16 samples per pixel are slow |
| Dynamic Lights, 32, 8, none | The loop over the lights in the final pass is slow |
| On a quarter of the picture | The final pass is slow |
| Nothing sent to the GPU | The GPU is what limits the game. What is left is the main thread's own speed |

## Reading a report

- **held up by:** what the main thread waited for, and how busy the GPU was.
- **main thread:** time by stage, each without the ones inside it. `game code` is the game itself, run by the ARM emulator,
  with the calls it makes to the port, except in the line about calls. `swap` and `GPU wait` are waiting.
- **GPU, timer:** the driver's timer for the whole frame. Drivers for GPUs that draw in tiles can be far off.
- **GPU, driver:** how long the kernel says the GPU worked for the game. Linux only, and the most reliable of them.
- **part by part:** 1 frame of 32 waits for the GPU after each part of the picture (`waited`), which works everywhere. Those
  frames are slower and not in the averages.
- **calls of the game to the port:** another frame of 32 times each of them. Not in the averages either.
- **target switches:** how often drawing went to another image and back in the middle of the scene.
- **clocks, heat, threads:** Linux only. Clocks far below the maximum while the game is slow mean that the machine saves
  power or is too hot. `slowed down` names what the kernel holds back.
- **HITCH:** a frame that took more than twice as long as usual, and what was going on in it. `code words compiled` is the
  emulator translating game code it had not met yet.

The code is in `src/perf_probe.cpp`, with the calculations in `src/perf_stats.h`. The parts left out for a test are
`render::Experiment`.
