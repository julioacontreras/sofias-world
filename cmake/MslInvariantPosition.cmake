# Marks every vertex output position of a Slang-generated MSL file [[invariant]]:
#   cmake -DMSL_FILE=<file.metal> -P MslInvariantPosition.cmake
# Slang writes vertex outputs as struct members `float4 x [[position]];` (fragment inputs take
# the position as a parameter, never with a `;` after it). With MTLCompileOptions
# preserveInvariance (MetalDevice.mm) or `metal -fpreserve-invariance` (EngineSlang.cmake), an
# invariant position is computed identically in every pipeline, so the passes that test depth
# Equal after the depth prepass cover exactly the pixels it wrote. Without it the compiler may
# optimize the prepass vertex shader differently (fast math), leaving pixels unshaded: black
# specks in alpha-tested foliage that TAA smears into flicker.
file(READ "${MSL_FILE}" msl)
string(REPLACE "[[position]];" "[[position, invariant]];" msl "${msl}")
file(WRITE "${MSL_FILE}" "${msl}")
