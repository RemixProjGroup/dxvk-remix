# RTX Remix Unit Test

Remix Unit Tests serve the purpose of evaluating the smallest functional components of operators or algorithms within Remix.
These tests currently focus on the important SSE operations and math algorithms used in Remix.

## Guidelines for Introducing Unit Tests

1. Add your test code to the folder (tests/rtx/unit). Don't forget to also include the new file in the project's build script, which is [tests/rtx/unit/meson.build].
2. Write straightforward code that directly invokes the functions being tested. Check result for each test, and if all tests yield the intended outcomes, the main function should return 0. In cases where any test fails, return -1.

## Requirements

- The new unit tests should have minimal number of dependencies. If there are too many dependencies, do refactoring on the code that is tested, and make sure it's compatible to the unit test.
- It is essential that the unit tests offer complete coverage. This requires a carefully design of the test data to cover every possible branch and scenario. Make sure the expected result are correct. Moreover, for ease of debugging, put comments with details about each test.
- In cases where a test fails to deliver the expected outcome, it is important to do error handling and descriptive logging.
- The tests run in CI on a runner without a GPU, in the debug, debugoptimized and release builds. A test must not need a Vulkan device, and its asserts must hold in all three builds.

## Running Locally

Build and run the tests in their own build dir (`_Comp64UnitTest`), not in a game build dir. From the repository root, in a shell with the Visual Studio x64 environment (`vcvarsall.bat x64`):

```powershell
meson setup --buildtype release --backend ninja _Comp64UnitTest
cd _Comp64UnitTest
meson compile unit_tests
meson install --tags unit      # copies the DLLs the tests load next to them
meson test --verbose           # or: meson test --verbose <test name>
```

The [`run-unit-tests` skill](../.agents/skills/run-unit-tests/SKILL.md) has the exact commands and the build rules. On Linux, see the [Linux build page](../wiki/developers/building-linux.md#unit-tests).