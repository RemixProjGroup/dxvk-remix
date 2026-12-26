# shader_answers

Runs world-space capture's pixel shader analysis (`src/dxso/dxso_analysis.*`, `dxso_surface_colour.*`, `dxso_input_reach.*`, `dxso_shader_math.*`) on shaders from a file and
prints what it answers: sampler roles, base colour, colour behind lighting, surface colour, tints and coordinates, the textures it mixes as layers of a
surface (laid over each other, or by weights from the vertices), which inputs are a vertex colour,
whether it can follow every instruction, and the result of running the shader on the CPU for fixed inputs. No game, runtime or graphics card is needed,
so a change to the analysis can be tried on every shader of a game, or of a mod, in minutes.

```
tools/shader_answers/build.sh [OUT]          builds natively on Linux with clang++; OUT defaults to _output/shader_answers
shader_answers SHADERS.bin                   one line of JSON per shader
```

`SHADERS.bin` holds, for each shader, its size in bytes (32 bits, little endian) and its bytecode, one after the other. Any tool that can list a game's
shaders can write such a file, for example a d3d9 proxy that saves the bytecode it sees in `CreatePixelShader`.

The analysis is compiled from this source tree, not copied. `plain_include.h` stands in for the headers that pull in the renderer and Windows; when the
analysis starts to use something new from them, the build fails and says what is missing. Address and undefined behaviour checks are on, so a shader that makes the
analysis read out of bounds ends the program with an error; the last line printed is the shader it was at.

`test.sh` builds it and checks a shader it must understand, one it must not, and damaged files.
