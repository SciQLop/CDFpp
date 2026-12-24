project(
  'pycdfpp',
  'cpp','c',
  meson_version: '>= 0.64.0',
  version : run_command('scripts/version.py',
                        capture:true,
                        env:{'SRC_ROOT':meson.project_source_root()}
                        ).stdout().strip() ,
  default_options : ['warning_level=3', 'cpp_std=c++20', 'default_library=static', 'buildtype=release'],
  license : 'MIT'
)

if get_option('buildtype').contains('debug')
    add_project_arguments('-DCDFPP_ENABLE_ASSERT', language : ['cpp'])
    add_project_arguments('-DCDFPP_HEDLEY', language : ['cpp'])
endif


conf_data = configuration_data()
conf_data.set_quoted('CDFPP_VERSION', meson.project_version())

if get_option('use_libdeflate')
    conf_data.set('CDFpp_USE_LIBDEFLATE', true)
endif

if get_option('use_nomap')
    conf_data.set('CDFpp_USE_NOMAP', true)
endif

if(target_machine.endian() == 'big')
    conf_data.set('CDFpp_BIG_ENDIAN', true)
    conf_data.set('CDFpp_ENCODING', 'cdf_encoding::IBMRS')
else
    conf_data.set('CDFpp_LITTLE_ENDIAN', true)
    conf_data.set('CDFpp_ENCODING', 'cdf_encoding::IBMPC')
endif
cpp = meson.get_compiler('cpp')
# Global so that the static dependencies linked into the Python module (fmt, libdeflate, ...)
# don't export their symbols either. Meson forbids global arguments in subprojects: there, the
# parent project decides.
if not meson.is_subproject()
    if('clang'==cpp.get_id())
        add_global_arguments('-fsized-deallocation', language : 'cpp')
        add_global_arguments('-fvisibility=hidden', language : 'cpp')
    endif
    if('gcc'==cpp.get_id())
        add_global_arguments('-fvisibility=hidden', language : 'cpp')
    endif
endif


pybind11_dep = dependency('pybind11')
hedley_dep = dependency('hedley')
fmt_dep = dependency('fmt')
cpp_utils_dep = dependency('cpp_utils', fallback : ['cpp_utils', 'cpp_utils_dep'],
                            default_options: ['with_tests=false'])
# WebAssembly gets SIMD time conversions only when built with -msimd128 (wacdfpp's cross files).
wasm_simd = target_machine.cpu_family().startswith('wasm') and cpp.get_define('__wasm_simd128__') != ''
if target_machine.cpu_family() == 'x86_64' or wasm_simd
    xsimd_dep = dependency('xsimd')
else
    xsimd_dep = dependency('', required: false)
endif

if build_machine.system() == 'windows'
    link_args = ['-static-libstdc++','-static-libgcc','-static']
elif build_machine.system() == 'darwin' and cpp.get_id() != 'clang'
    link_args = ['-static-libstdc++','-static-libgcc']
else
    link_args = []
endif

if('emscripten'==cpp.get_id())
    link_args += ['-fexceptions']
    compile_args = ['-fexceptions']
else
    compile_args = []
endif

if get_option('use_libdeflate')
    zlib_dep = dependency('libdeflate')
else
    if build_machine.system() == 'windows'
        zlib_dep = meson.get_compiler('cpp').find_library('z', static: true, required:false)
        if not zlib_dep.found()
            zlib_dep = dependency('zlib', main : true, static: true)
        endif
    else
        zlib_dep = dependency('zlib', main : true, fallback : ['zlib', 'zlib_dep'])
    endif
endif


cdfpp_headers = files(
    'include/cdfpp/attribute.hpp',
    'include/cdfpp/cdf-map.hpp',
    'include/cdfpp/variable.hpp',
    'include/cdfpp/cdf.hpp',
    'include/cdfpp/cdf-helpers.hpp',
    'include/cdfpp/cdf-parallel.hpp',
    'include/cdfpp/cdf-repr.hpp',
    'include/cdfpp/cdf-data.hpp',
    'include/cdfpp/cdf-debug.hpp',
    'include/cdfpp/cdf-enums.hpp',
    'include/cdfpp/cdf-file.hpp',
    'include/cdfpp/chrono/cdf-chrono.hpp',
    'include/cdfpp/chrono/cdf-chrono-constants.hpp',
    'include/cdfpp/chrono/cdf-leap-seconds.h',
    'include/cdfpp/cdf-io/cdf-io.hpp',
    'include/cdfpp/cdf-io/common.hpp',
    'include/cdfpp/cdf-io/desc-records.hpp',
    'include/cdfpp/cdf-io/endianness.hpp',
    'include/cdfpp/cdf-io/majority-swap.hpp',
    'include/cdfpp/cdf-io/md5.hpp',
    'include/cdfpp/cdf-io/decompression.hpp',
    'include/cdfpp/cdf-io/compression.hpp',
    'include/cdfpp/cdf-io/zlib.hpp',
    'include/cdfpp/cdf-io/rle.hpp',
    'include/cdfpp/cdf-io/libdeflate.hpp',
    'include/cdfpp/cdf-io/loading/loading.hpp',
    'include/cdfpp/cdf-io/loading/records-loading.hpp',
    'include/cdfpp/cdf-io/loading/attribute.hpp',
    'include/cdfpp/cdf-io/loading/buffers.hpp',
    'include/cdfpp/cdf-io/loading/variable.hpp',
    'include/cdfpp/cdf-io/saving/saving.hpp',
    'include/cdfpp/cdf-io/saving/records-saving.hpp',
    'include/cdfpp/cdf-io/saving/buffers.hpp',
    'include/cdfpp/cdf-io/saving/disk-sync.hpp',
    'include/cdfpp/cdf-io/saving/create_records.hpp',
    'include/cdfpp/cdf-io/saving/file-layout.hpp',
    'include/cdfpp/cdf-io/saving/utf8-text.hpp',
    'include/cdfpp/cdf-io/saving/layout_records.hpp',
    'include/cdfpp/cdf-io/saving/link_records.hpp'
)

if get_option('with_experimental_zstd')
    conf_data.set('CDFPP_USE_ZSTD', true)
    # Library only: CDFpp uses zstd's single-shot API. Multithreading adds -pthread, which breaks
    # emscripten builds (web app, Pyodide wheels); the CLI programs (and the zlib/lzma/lz4 they
    # link) would otherwise be installed into the Python wheels.
    zstd_dep = dependency('libzstd', default_options : ['multi_thread=disabled', 'bin_programs=false', 'zlib=disabled', 'lzma=disabled', 'lz4=disabled'])
    cdfpp_headers += files(
        'include/cdfpp/cdf-io/zstd.hpp'
    )
else
    zstd_dep = declare_dependency()
endif

if get_option('with_experimental_blosc2')
    conf_data.set('CDFPP_USE_BLOSC2', true)
    blosc2_dep = dependency('blosc2')
    cdfpp_headers += files(
        'include/cdfpp/cdf-io/blosc2.hpp'
    )
else
    blosc2_dep = declare_dependency()
endif

subdir('simd')
if cdfpp_no_simd
    conf_data.set('CDFPP_NO_SIMD', true)
endif

# The build options that change what the headers compile (codecs, SIMD) live in this header,
# so code using an installed CDFpp, or CDFpp as a subproject, sees the same configuration.
configure_file(output : 'cdfpp_config.h',
               install : true,
               install_dir : get_option('includedir'),
               configuration : conf_data)


pycdfpp_headers = files(
    'pycdfpp/chrono.hpp',
    'pycdfpp/collections.hpp',
    'pycdfpp/cdf.hpp',
    'pycdfpp/attribute.hpp',
    'pycdfpp/variable.hpp',
    'pycdfpp/enums.hpp',
    'pycdfpp/repr.hpp',
    'pycdfpp/debug.hpp'
)

cdfpp_extra_files = files(
    'pyproject.toml',
    'README.md',
    'version.txt',
    'scripts/build_wheel.py',
    'scripts/CDF.hexpat',
    'tests/resources/make_cdf.py',
    'tests/python_loading/test.py',
    'tests/python_saving/test.py',
    'tests/python_variable_set_values/test.py',
    'tests/python_skeletons/test.py',
    'tests/python_chrono/test.py',
    'tests/full_corpus/test.py',
    '.github/workflows/CI.yml',
    '.github/workflows/tests-with-coverage.yml',
    '.github/dependabot.yml'
)

cdfpp_doc_extra_files =  files(
'docs/conf.py',
'docs/Makefile',
'docs/requirements.txt',
'docs/index.rst',
'docs/authors.rst',
'docs/contributing.rst',
'docs/history.rst',
'docs/installation.rst',
'docs/examples/index.rst',
'docs/examples/Loading_CDF.ipynb',
'docs/examples/Creating_CDF.ipynb'
)

cdfpp_dep_inc = include_directories('include', '.')

# The compiled part of CDFpp: the SIMD time conversions on x86 (the rest is headers).
cdfpp_libs = []
if cdfpp_simd_sources.length() > 0
    cdfpp_libs += static_library('cdfpp', cdfpp_simd_sources,
        link_whole : cdfpp_simd_libs,
        cpp_args : cdfpp_simd_args,
        include_directories : cdfpp_dep_inc,
        dependencies : [xsimd_dep, hedley_dep, fmt_dep, cpp_utils_dep],
        install : true)
endif

cdfpp_dep = declare_dependency(include_directories: cdfpp_dep_inc,
                                dependencies: [zlib_dep, hedley_dep, fmt_dep, zstd_dep, blosc2_dep, cpp_utils_dep],
                                link_with : cdfpp_libs,
                                link_args : link_args,
                                compile_args : compile_args)
meson.override_dependency('cdfpp', cdfpp_dep)

import('pkgconfig').generate(
    name : 'cdfpp',
    description : 'Read and write NASA CDF files (C++20)',
    url : 'https://github.com/SciQLop/CDFpp',
    libraries : cdfpp_libs,
    requires : ['cpp_utils'],
)

if get_option('disable_python_wrapper') or meson.is_subproject()
    message('building without Python wrapper')
else
    subdir('pycdfpp')
    subdir('docs')
endif



install_subdir('include/cdfpp', install_dir : get_option('includedir'))

if get_option('with_experimental_wasm')
    subdir('wacdfpp')
endif

if get_option('with_tests')
    subdir('tests')
endif

if get_option('with_benchmarks')
    subdir('benchmarks')
endif

summary({
    'C': meson.get_compiler('c').cmd_array(),
    'C++': meson.get_compiler('cpp').cmd_array(),
    'Architecture': target_machine.cpu_family(),
        }, section: 'Compilers')

deps_summary = {
    'Hedley': hedley_dep.version(),
    'fmt': fmt_dep.version(),
}
if xsimd_dep.found()
    deps_summary += {'xsimd': xsimd_dep.version()}
endif
summary(deps_summary, section: 'Dependencies')

summary({
    'CDFpp version': meson.project_version(),
    'Build type': get_option('buildtype'),
    'Libdeflate support': get_option('use_libdeflate'),
    'NoMap support': get_option('use_nomap'),
    'Python wrapper': not get_option('disable_python_wrapper'),
    'Experimental Zstd support': get_option('with_experimental_zstd'),
    'Experimental Blosc2 support': get_option('with_experimental_blosc2'),
    'Experimental Wasm support': get_option('with_experimental_wasm'),
    'Tests': get_option('with_tests'),
    'Benchmarks': get_option('with_benchmarks')
        }, section: 'Configuration Options')
