# mtune is header only - the binary is the standalone tuner for .mtd trace files
# without meson: g++ -O3 -std=c++20 -fopenmp -Iinclude src/main.cpp -o mtune
mtune_omp_dep = dependency('openmp', required: false)

mtune = executable('mtune',
           'src/main.cpp',
           install : true,
           include_directories: 'include',
           dependencies: [mtune_omp_dep])

mtune_selftest = executable('mtune-selftest',
           'tests/selftest.cpp',
           include_directories: 'include',
           dependencies: [mtune_omp_dep])

test('mtune-selftest', mtune_selftest)
