dxso_src = files([
  'dxso_common.cpp',
  'dxso_options.cpp',
  'dxso_module.cpp',
  'dxso_reader.cpp',
  'dxso_header.cpp',
  'dxso_ctab.cpp',
  'dxso_util.cpp',
  'dxso_code.cpp',
  'dxso_tables.cpp',
  'dxso_decoder.cpp',
  'dxso_analysis.cpp',
  'dxso_cutout.cpp',
  'dxso_input_reach.cpp',
  'dxso_surface_colour.cpp',
  'dxso_colour_form.cpp',
  'dxso_layer_recipe.cpp',
  'dxso_texture_roles.cpp',
  'dxso_shader_math.cpp',
  'dxso_output_constants.cpp',
  'dxso_mesh_place.cpp',
  'dxso_table_copies.cpp',
  'dxso_compiler.cpp',
  'dxso_enums.cpp'
])

dxso_lib = static_library('dxso', dxso_src,
  include_directories : [ dxvk_include_path, dxvk_shader_include_path, usd_include_paths ],
  override_options    : ['cpp_std='+dxvk_cpp_std])

dxso_dep = declare_dependency(
  link_with           : [ dxso_lib ],
  include_directories : [ dxvk_include_path ])
