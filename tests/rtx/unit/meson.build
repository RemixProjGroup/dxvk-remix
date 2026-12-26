#############################################################################
# Copyright (c) 2023-2026, NVIDIA CORPORATION. All rights reserved.
#
# Permission is hereby granted, free of charge, to any person obtaining a
# copy of this software and associated documentation files (the "Software"),
# to deal in the Software without restriction, including without limitation
# the rights to use, copy, modify, merge, publish, distribute, sublicense,
# and/or sell copies of the Software, and to permit persons to whom the
# Software is furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in
# all copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
# THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
# FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
# DEALINGS IN THE SOFTWARE.
#############################################################################

test_unit_deps = [ dxvk_deps, dxvk_extradep, util_dep, tracy_dep ]

test_env = environment({'MALLOC_PERTURB_': '0'})

# The build-tree paths of the DLLs some tests load, compiled in so the tests also run without their arguments
# (test_dll_path.h). meson test still passes the paths as arguments.
test_d3d9_dll_define = cpp_define_prefix + 'TEST_D3D9_DLL_PATH="' + fs.as_posix(d3d9_dll.full_path()) + '"'
test_remix_categories_dll_define = cpp_define_prefix + 'TEST_REMIX_CATEGORIES_DLL_PATH="' + fs.as_posix(remix_categories_plugin.full_path()) + '"'
test_remix_particle_system_dll_define = cpp_define_prefix + 'TEST_REMIX_PARTICLE_SYSTEM_DLL_PATH="' + fs.as_posix(remix_particle_system_plugin.full_path()) + '"'

# include remix deps on the search path
foreach external_dll : external_dll_paths
  test_env.append('PATH', external_dll)
endforeach

tests = []

exe = executable('test_auto_camera', files('test_auto_camera.cpp', '../../../src/d3d9/d3d9_shader_matrix.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_auto_camera', exe, env: test_env)
tests += exe

exe = executable('test_shader_matrix', files('test_shader_matrix.cpp', '../../../src/d3d9/d3d9_shader_matrix.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_shader_matrix', exe, env: test_env)
tests += exe

exe = executable('test_shader_material', files('test_shader_material.cpp', '../../../src/d3d9/d3d9_shader_material.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_shader_material', exe, env: test_env)
tests += exe

exe = executable('test_wait_limit', files('test_wait_limit.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_wait_limit', exe, env: test_env)
tests += exe

exe = executable('test_shader_light', files('test_shader_light.cpp', '../../../src/d3d9/d3d9_shader_light.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_shader_light', exe, env: test_env)
tests += exe

exe = executable('test_shader_modulation', files('test_shader_modulation.cpp', '../../../src/dxso/dxso_analysis.cpp', '../../../src/dxso/dxso_shader_math.cpp', '../../../src/dxso/dxso_tables.cpp', '../../../src/dxso/dxso_decoder.cpp', '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_shader_modulation', exe, env: test_env)
tests += exe

exe = executable('test_cutout', files('test_cutout.cpp',
  '../../../src/dxso/dxso_cutout.cpp', '../../../src/dxso/dxso_surface_colour.cpp', '../../../src/dxso/dxso_input_reach.cpp', '../../../src/dxso/dxso_tables.cpp', '../../../src/dxso/dxso_decoder.cpp',
  '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_cutout', exe, env: test_env)
tests += exe

exe = executable('test_colour_form', files('test_colour_form.cpp',
  '../../../src/dxso/dxso_colour_form.cpp', '../../../src/dxso/dxso_input_reach.cpp', '../../../src/dxso/dxso_tables.cpp', '../../../src/dxso/dxso_decoder.cpp',
  '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_colour_form', exe, env: test_env)
tests += exe

exe = executable('test_layer_recipe', files('test_layer_recipe.cpp',
  '../../../src/dxso/dxso_layer_recipe.cpp', '../../../src/dxso/dxso_shader_math.cpp', '../../../src/dxso/dxso_input_reach.cpp',
  '../../../src/dxso/dxso_output_constants.cpp',
  '../../../src/dxso/dxso_analysis.cpp', '../../../src/dxso/dxso_tables.cpp', '../../../src/dxso/dxso_decoder.cpp',
  '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp', '../../../src/dxso/dxso_enums.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_layer_recipe', exe, env: test_env)
tests += exe

exe = executable('test_texture_roles', files('test_texture_roles.cpp',
  '../../../src/dxso/dxso_texture_roles.cpp', '../../../src/dxso/dxso_layer_recipe.cpp', '../../../src/dxso/dxso_shader_math.cpp',
  '../../../src/dxso/dxso_input_reach.cpp', '../../../src/dxso/dxso_output_constants.cpp',
  '../../../src/dxso/dxso_analysis.cpp', '../../../src/dxso/dxso_tables.cpp', '../../../src/dxso/dxso_decoder.cpp',
  '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp', '../../../src/dxso/dxso_enums.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_texture_roles', exe, env: test_env)
tests += exe

exe = executable('test_water_normals', files('test_water_normals.cpp', '../../../src/dxvk/rtx_render/rtx_water_normals.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_water_normals', exe, env: test_env)
tests += exe

exe = executable('test_material_probe', files('test_material_probe.cpp', '../../../src/dxvk/rtx_render/rtx_material_probe_math.cpp',
  '../../../src/dxvk/rtx_render/rtx_material_probe_schedule.cpp', '../../../src/dxvk/rtx_render/rtx_ground_ratio.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_material_probe', exe, env: test_env)
tests += exe

exe = executable('test_shader_math', files('test_shader_math.cpp',
  '../../../src/dxso/dxso_shader_math.cpp', '../../../src/dxso/dxso_analysis.cpp', '../../../src/dxso/dxso_tables.cpp',
  '../../../src/dxso/dxso_decoder.cpp', '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_shader_math', exe, env: test_env, args: [join_paths(global_src_root_norm, 'tools', 'shader_lab', 'shaders', 'scene_ps.hlsl'),
  join_paths(global_src_root_norm, 'tools', 'shader_lab', 'shaders', 'scene_vs.hlsl')])
tests += exe

exe = executable('test_output_constants', files('test_output_constants.cpp',
  '../../../src/dxso/dxso_output_constants.cpp', '../../../src/dxso/dxso_tables.cpp', '../../../src/dxso/dxso_decoder.cpp',
  '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp', '../../../src/dxso/dxso_enums.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_output_constants', exe, env: test_env)
tests += exe

exe = executable('test_table_copies', files('test_table_copies.cpp',
  '../../../src/dxso/dxso_table_copies.cpp', '../../../src/dxso/dxso_mesh_place.cpp',
  '../../../src/dxso/dxso_output_constants.cpp', '../../../src/dxso/dxso_tables.cpp',
  '../../../src/dxso/dxso_decoder.cpp', '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp',
  '../../../src/dxso/dxso_reader.cpp', '../../../src/dxso/dxso_enums.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_table_copies', exe, env: test_env)
tests += exe

exe = executable('test_mesh_place', files('test_mesh_place.cpp',
  '../../../src/dxso/dxso_mesh_place.cpp', '../../../src/dxso/dxso_table_copies.cpp',
  '../../../src/dxso/dxso_output_constants.cpp', '../../../src/dxso/dxso_tables.cpp',
  '../../../src/dxso/dxso_decoder.cpp', '../../../src/dxso/dxso_code.cpp', '../../../src/dxso/dxso_ctab.cpp',
  '../../../src/dxso/dxso_reader.cpp', '../../../src/dxso/dxso_enums.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_mesh_place', exe, env: test_env)
tests += exe

exe = executable('test_capture_plan', files('test_capture_plan.cpp',
  '../../../src/dxso/dxso_output_constants.cpp', '../../../src/dxso/dxso_input_reach.cpp', '../../../src/dxso/dxso_analysis.cpp',
  '../../../src/dxso/dxso_shader_math.cpp', '../../../src/dxso/dxso_tables.cpp', '../../../src/dxso/dxso_decoder.cpp', '../../../src/dxso/dxso_code.cpp',
  '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp', '../../../src/dxso/dxso_enums.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_capture_plan', exe, env: test_env)
tests += exe

exe = executable('test_place_history', files('test_place_history.cpp', '../../../src/frontends/translator/instance_matcher.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_place_history', exe, env: test_env)
tests += exe

exe = executable('test_dxso_ctab', files('test_dxso_ctab.cpp', '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_dxso_ctab', exe, env: test_env)
tests += exe

# The template's own sources, so that it keeps compiling and the runtime keeps reading the tables it writes.
exe = executable('test_capture_proxy_template', files('test_capture_proxy_template.cpp',
  '../../../examples/world_space_capture_proxy/src/constant_table.cpp', '../../../examples/world_space_capture_proxy/src/shader_names.cpp',
  '../../../src/dxso/dxso_ctab.cpp', '../../../src/dxso/dxso_reader.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_capture_proxy_template', exe, env: test_env)
tests += exe

exe = executable('test_external_effect_manifest', files('test_external_effect_manifest.cpp'), include_directories : test_include_path, dependencies : [ test_unit_deps, d3d9_dep ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
# The sample effects are handed in so they are parsed as part of the test: they
# are the worked documentation for the format, and one that stopped loading
# would otherwise only be noticed by whoever copied it.
test('test_external_effect_manifest', exe, env: test_env, args: [ join_paths(global_src_root_norm, 'examples', 'remixfx') ])
tests += exe

exe = executable('fastop_minmax',  files('test_fastop_minmax.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('fastop_minmax', exe, env: test_env)
tests += exe

exe = executable('fastop_copysubtract',  files('test_fastop_copysubtract.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('fastop_copysubtract', exe, env: test_env)
tests += exe

exe = executable('fastop_parallelmemcpy',  files('test_fastop_parallelmemcpy.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('fastop_parallelmemcpy', exe, env: test_env)
tests += exe

exe = executable('util_threadpool',  files('test_util_threadpool.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('util_threadpool', exe, env: test_env, timeout: 60)
tests += exe

exe = executable('test_intersection_helper_sat',  files('test_intersection_helper_sat.cpp'), include_directories : test_include_path,  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_intersection_helper_sat', exe, env: test_env)
tests += exe

exe = executable('test_retained_buffer_table',  files('test_retained_buffer_table.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_retained_buffer_table', exe, env: test_env)
tests += exe

exe = executable('test_pending_slot_queues',  files('test_pending_slot_queues.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_pending_slot_queues', exe, env: test_env)
tests += exe

exe = executable('test_omm_request_stats_purge',  files('test_omm_request_stats_purge.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_omm_request_stats_purge', exe, env: test_env)
tests += exe

exe = executable('test_pipecache_save_policy',  files('test_pipecache_save_policy.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_pipecache_save_policy', exe, env: test_env)
tests += exe

exe = executable('test_bindless_buffer_mirror',  files('test_bindless_buffer_mirror.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_bindless_buffer_mirror', exe, env: test_env)
tests += exe

exe = executable('test_texture_transform', files('test_texture_transform.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_texture_transform', exe, env: test_env)
tests += exe

exe = executable('test_surface_cutout', files('test_surface_cutout.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_surface_cutout', exe, env: test_env)
tests += exe

exe = executable('test_color_grade',  files('test_color_grade.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_color_grade', exe, env: test_env)
tests += exe

exe = executable('test_decal_rank',  files('test_decal_rank.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_decal_rank', exe, env: test_env)
tests += exe

exe = executable('test_numos_game_fog',  files('test_numos_game_fog.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_numos_game_fog', exe, env: test_env)
tests += exe

exe = executable('test_game_sky_light',  files('test_game_sky_light.cpp'),
  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_game_sky_light', exe, env: test_env)
tests += exe

exe = executable('test_zones',  files('test_zones.cpp'), dependencies : [ test_unit_deps, numos_dep ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_zones', exe, env: test_env)
tests += exe

exe = executable('test_upscaler_fallback',  files('test_upscaler_fallback.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_upscaler_fallback', exe, env: test_env)
tests += exe

exe = executable('test_config_layer_blend',  files('test_config_layer_blend.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_config_layer_blend', exe, env: test_env)
tests += exe

exe = executable('test_material_update',  files('test_material_update.cpp'), include_directories : remix_api_include_path, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_material_update', exe, env: test_env)
tests += exe

exe = executable('test_remix_api_version',  files('test_remix_api_version.cpp'), include_directories : remix_api_include_path, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_remix_api_version', exe, env: test_env)
tests += exe

exe = executable('test_texture_update',  files('test_texture_update.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_texture_update', exe, env: test_env)
tests += exe

exe = executable('test_pnext',  files('test_pnext.cpp'), include_directories : remix_api_include_path,  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_pnext', exe, env: test_env)
tests += exe

exe = executable('test_spatial_map',  files('test_spatial_map.cpp'), include_directories : remix_api_include_path,  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_spatial_map', exe, env: test_env)
tests += exe

exe = executable('test_documentation',  files('test_documentation.cpp'), include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll ], cpp_args : [ test_d3d9_dll_define ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_documentation', exe, env: test_env, priority : -50, args: d3d9_dll.full_path())
tests += exe

exe = executable('test_graph_documentation',  files('test_graph_documentation.cpp'), include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll ], cpp_args : [ test_d3d9_dll_define ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_graph_documentation', exe, env: test_env, priority : -50, args: d3d9_dll.full_path())
tests += exe

# The Remix Logic option write policy and the catalogue's game value table (self-contained, no runtime link).
exe = executable('test_graph_option_write_policy',  files('test_graph_option_write_policy.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_graph_option_write_policy', exe, env: test_env)
tests += exe

# The game value formats and write-on-change logic of the Remix Logic game value components (self-contained).
exe = executable('test_game_value_components',  files('test_game_value_components.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_game_value_components', exe, env: test_env)
tests += exe

exe = executable('test_remix_categories', files('test_remix_categories.cpp'), dependencies : usd_dep, cpp_args : [ test_d3d9_dll_define, test_remix_categories_dll_define ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_remix_categories', exe, env: test_env, priority : -50, args: [ d3d9_dll.full_path(), remix_categories_plugin.full_path() ], depends: [ d3d9_dll, remix_categories_plugin ])
tests += exe

exe = executable('test_particle_system_schema', files('test_particle_system_schema.cpp'), dependencies : usd_dep, cpp_args : [ test_remix_particle_system_dll_define ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_particle_system_schema', exe, env: test_env, args: remix_particle_system_plugin.full_path(), depends: remix_particle_system_plugin)
tests += exe

exe = executable('test_particle_drag', files('test_particle_drag.cpp'), include_directories : test_include_path, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_particle_drag', exe, env: test_env)
tests += exe

exe = executable('test_particle_system_key', files('test_particle_system_key.cpp'), include_directories : test_include_path, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_particle_system_key', exe, env: test_env)
tests += exe

exe = executable('test_graph_usd_parser',  files('graph/test_component.h', 'graph/test_flexible_component.h', 'graph/test_flexible_component.cpp', 'test_graph_usd_parser.cpp'),
  include_directories : test_include_path, dependencies : [ test_unit_deps, d3d9_dep ], link_with: [ d3d9_dll, dxvk_lib ] , win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_graph_usd_parser', exe, env: test_env)
tests += exe

exe = executable('test_zones_usd', files('test_zones_usd.cpp'),
  include_directories : test_include_path, dependencies : [ test_unit_deps, d3d9_dep ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options : ['cpp_std='+dxvk_cpp_std])
test('test_zones_usd', exe, env: test_env)
tests += exe

exe = executable('test_replacement_graph_lifetime', files('test_replacement_graph_lifetime.cpp'),
  include_directories : test_include_path, dependencies : [ test_unit_deps, d3d9_dep ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options : ['cpp_std='+dxvk_cpp_std])
test('test_replacement_graph_lifetime', exe, env: test_env)
tests += exe

exe = executable('test_hot_reload', files('test_hot_reload.cpp'),
  include_directories : test_include_path, dependencies : [ test_unit_deps, d3d9_dep ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_hot_reload', exe, env: test_env)
tests += exe

exe = executable('test_transform_components',  files('test_transform_components.cpp'), 
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ] , win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_transform_components', exe, env: test_env)
tests += exe

exe = executable('test_rtx_option',  files('test_rtx_option.cpp'), 
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ] , win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_rtx_option', exe, env: test_env)
tests += exe

# The Remix Logic option write components (rtx_option_write_utils.h) and RtxOptionImpl::writeLayerValue.
exe = executable('test_option_write_components',  files('test_option_write_components.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ] , win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_option_write_components', exe, env: test_env)
tests += exe

exe = executable('test_option_layer_export',  files('test_option_layer_export.cpp'), 
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ] , win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_option_layer_export', exe, env: test_env)
tests += exe

exe = executable('test_preserved_object_picking',  files('test_preserved_object_picking.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ] , win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_preserved_object_picking', exe, env: test_env)
tests += exe

exe = executable('test_f16tof32',  files('test_f16tof32.cpp'),  include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_f16tof32', exe, env: test_env)
tests += exe

# SCCR: cone generator soundness against a brute-force reference (self-contained, no runtime link).
exe = executable('test_pom_cone_map',  files('test_pom_cone_map.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_pom_cone_map', exe, env: test_env, timeout: 120)
tests += exe

# SCCR shell tracing: the shell adjacency build on small meshes (self-contained, no runtime link).
exe = executable('test_sccr_shell',  files('test_sccr_shell.cpp', '../../../src/dxvk/rtx_render/rtx_fork_sccr_shell_cpu.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_sccr_shell', exe, env: test_env)
tests += exe

# SCCR shell tracing: the prism march against plain POM and a brute-force reference (self-contained).
exe = executable('test_sccr_shell_march',  files('test_sccr_shell_march.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_sccr_shell_march', exe, env: test_env, timeout: 120)
tests += exe

# The decisions behind in-place mesh refreshes and particle BLAS rebuilds (self-contained, no runtime link).
exe = executable('test_mesh_refresh',  files('test_mesh_refresh.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_mesh_refresh', exe, env: test_env)
tests += exe

# The argument checks and back-to-front order of host particle batches (self-contained, no runtime link).
exe = executable('test_host_particles',  files('test_host_particles.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_host_particles', exe, env: test_env)
tests += exe

# The raster particles' scene test helpers: the jittered render-pixel mapping and the silhouette sharpening (self-contained).
exe = executable('test_raster_particle_edge',  files('test_raster_particle_edge.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_raster_particle_edge', exe, env: test_env)
tests += exe

# The input checks of the scene interface boundary (self-contained, no runtime link).
exe = executable('test_scene_input',  files('test_scene_input.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_scene_input', exe, env: test_env)
tests += exe

exe = executable('test_legacy_material_fresnel', files('test_legacy_material_fresnel.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_legacy_material_fresnel', exe, env: test_env)
tests += exe

exe = executable('test_rendered_picture', files('test_rendered_picture.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_rendered_picture', exe, env: test_env)
tests += exe

exe = executable('test_unordered_surface', files('test_unordered_surface.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_unordered_surface', exe, env: test_env)
tests += exe

exe = executable('test_grazing_follows_f0', files('test_grazing_follows_f0.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_grazing_follows_f0', exe, env: test_env)
tests += exe

exe = executable('test_specular_occlusion', files('test_specular_occlusion.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_specular_occlusion', exe, env: test_env)
tests += exe

exe = executable('test_wind_deform', files('test_wind_deform.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_wind_deform', exe, env: test_env)
tests += exe

exe = executable('test_bsdf_energy', files('test_bsdf_energy.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_bsdf_energy', exe, env: test_env)
tests += exe

exe = executable('test_bsdf_material_params', files('test_bsdf_material_params.cpp'),
  include_directories : [ test_include_path, remix_api_include_path ], dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_bsdf_material_params', exe, env: test_env)
tests += exe

exe = executable('test_bsdf_coat', files('test_bsdf_coat.cpp'),
  include_directories : [ test_include_path, remix_api_include_path ], dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_bsdf_coat', exe, env: test_env)
tests += exe

exe = executable('test_bsdf_split_psr', files('test_bsdf_split_psr.cpp'),
  include_directories : [ test_include_path, remix_api_include_path ], dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_bsdf_split_psr', exe, env: test_env)
tests += exe

exe = executable('test_bsdf_fuzz', files('test_bsdf_fuzz.cpp'),
  include_directories : [ test_include_path, remix_api_include_path ], dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_bsdf_fuzz', exe, env: test_env)
tests += exe

exe = executable('test_bsdf_thin_film', files('test_bsdf_thin_film.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_bsdf_thin_film', exe, env: test_env)
tests += exe

exe = executable('test_bsdf_f82', files('test_bsdf_f82.cpp'),
  include_directories : [ test_include_path, remix_api_include_path ], dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_bsdf_f82', exe, env: test_env)
tests += exe

exe = executable('test_hex_tiling', files('test_hex_tiling.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_hex_tiling', exe, env: test_env)
tests += exe

exe = executable('test_indirect_split', files('test_indirect_split.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_indirect_split', exe, env: test_env)
tests += exe

exe = executable('test_light_data_merge', files('test_light_data_merge.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_light_data_merge', exe, env: test_env)
tests += exe

exe = executable('test_light_gobo', files('test_light_gobo.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_light_gobo', exe, env: test_env)
tests += exe

# The bounce light factor of API lights: the struct, the light's stored value and its packed flag bits.
exe = executable('test_light_indirect_scale', files('test_light_indirect_scale.cpp'),
  include_directories : [ test_include_path, remix_api_include_path ], dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_light_indirect_scale', exe, env: test_env)
tests += exe

# The free camera's maths: level horizon, directions, frame rate independence and start offset.
exe = executable('test_free_camera_math',  files('test_free_camera_math.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_free_camera_math', exe, env: test_env)
tests += exe

# The free camera's saved positions and camera paths, and their files.
exe = executable('test_camera_path',  files('test_camera_path.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_camera_path', exe, env: test_env)
tests += exe

# The clipboard copy of screenshots. Without an argument it leaves the clipboard alone.
exe = executable('test_image_clipboard',  files('test_image_clipboard.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_image_clipboard', exe, env: test_env)
tests += exe

# The formats the terrain baker reads sRGB replacement textures with.
tests += exe

# The format of a replacement texture before its image is loaded, and those the terrain baker reads sRGB textures with.
exe = executable('test_texture_srgb_formats', files('test_texture_srgb_formats.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_texture_srgb_formats', exe, env: test_env)
tests += exe

# Anti-culling with the free camera: the gate, the kept-cut rule and the lifetime policy against the game frustum.
exe = executable('test_anticulling_game_frustum', files('test_anticulling_game_frustum.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_anticulling_game_frustum', exe, env: test_env)
tests += exe

# A replacement instance's lifetime: marked seen in the frame of its draw, anti-culling exemptions.
exe = executable('test_replacement_instance_lifetime', files('test_replacement_instance_lifetime.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_replacement_instance_lifetime', exe, env: test_env)
tests += exe

# The replacement switches rebuild the objects the scene keeps between frames.
exe = executable('test_replacement_switches', files('test_replacement_switches.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_replacement_switches', exe, env: test_env)
tests += exe

# The RayQuery G-buffer slim variant coverage over every feature combination (self-contained, no runtime link).
exe = executable('test_gbuffer_variant_coverage',  files('test_gbuffer_variant_coverage.cpp'),  dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_gbuffer_variant_coverage', exe, env: test_env)
tests += exe

# The software opacity micromap gating rules (self-contained, no runtime link).
exe = executable('test_software_omm',  files('test_software_omm.cpp'), include_directories : test_include_path, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_software_omm', exe, env: test_env)
# The Remix API struct discovery tables and the ignored-struct log (self-contained, no runtime link).
exe = executable('test_remix_api_discovery', files('test_remix_api_discovery.cpp'), include_directories : remix_api_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_remix_api_discovery', exe, env: test_env)
tests += exe

exe = executable('test_remix_api_asset_name', files('test_remix_api_asset_name.cpp'), dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_remix_api_asset_name', exe, env: test_env)
tests += exe

# Multicore worker-pool and parallel stripe scaling rules (self-contained, no runtime link).
exe = executable('test_worker_scaling', files('test_worker_scaling.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_worker_scaling', exe, env: test_env)
tests += exe

# The Remix API slots that InitializeLibrary hands to each client version, called without a device.
exe = executable('test_remix_api_slots', files('test_remix_api_slots.cpp'),
  include_directories : [ test_include_path, remix_api_include_path ], dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_remix_api_slots', exe, env: test_env)
tests += exe

# The pure parts of the scene update's speed fixes (self-contained, no runtime link).
exe = executable('test_perf_scheduling', files('test_perf_scheduling.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_perf_scheduling', exe, env: test_env)
tests += exe

# Which render targets nothing reads, for rtx.worldSpaceCapture.skipUnreadTargets (self-contained, no runtime link).
exe = executable('test_target_use', files('test_target_use.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_target_use', exe, env: test_env)
tests += exe

# Which captured draws run without pixel work, for rtx.worldSpaceCapture.captureWithoutPixels (self-contained, no runtime link).
exe = executable('test_capture_no_pixels', files('test_capture_no_pixels.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_capture_no_pixels', exe, env: test_env)
tests += exe

exe = executable('test_capture_reuse', files('test_capture_reuse.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_capture_reuse', exe, env: test_env)
tests += exe

# The buffers captured vertices go into (self-contained, no runtime link).
exe = executable('test_capture_pool', files('test_capture_pool.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_capture_pool', exe, env: test_env)
tests += exe

# Draws that need no preparation because nothing they read changed (self-contained, no runtime link).
exe = executable('test_unchanged_draw', files('test_unchanged_draw.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_unchanged_draw', exe, env: test_env)
tests += exe

# Which picture takes the ray traced image before the game's screen effects (self-contained, no runtime link).
exe = executable('test_scene_picture', files('test_scene_picture.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_scene_picture', exe, env: test_env)
tests += exe

# The tint of a plant by its place (self-contained, no runtime link).
exe = executable('test_foliage_tint', files('test_foliage_tint.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_foliage_tint', exe, env: test_env)
tests += exe

# The tint a mesh replacement takes from the game's vertex colors (self-contained, no runtime link).
exe = executable('test_vertex_color_tint', files('test_vertex_color_tint.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_vertex_color_tint', exe, env: test_env)
tests += exe

# When shaders count as compiled, for rtx.automation.writeShaderStatus (self-contained, no runtime link).
exe = executable('test_shader_status', files('test_shader_status.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_shader_status', exe, env: test_env)
tests += exe

# The containers that are filled and cleared every frame (self-contained, no runtime link).
exe = executable('test_frame_containers', files('test_frame_containers.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_frame_containers', exe, env: test_env)
tests += exe

# Results kept for parts of a buffer (self-contained, no runtime link).
exe = executable('test_memory_region_memoizer', files('test_memory_region_memoizer.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_memory_region_memoizer', exe, env: test_env)
tests += exe

# The lines of rtx.worldSpaceCapture.drawListIntervalFrames (self-contained, no runtime link).
exe = executable('test_draw_list', files('test_draw_list.cpp'), include_directories : test_include_path, dependencies : test_unit_deps, win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_draw_list', exe, env: test_env)
tests += exe

# The detail layers and the second texture coordinate set read from a USD mod.
exe = executable('test_usd_detail_layers', files('test_usd_detail_layers.cpp'),
  include_directories : test_include_path, dependencies : [ d3d9_dep, test_unit_deps ], link_with: [ d3d9_dll, dxvk_lib ], win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_usd_detail_layers', exe, env: test_env)
tests += exe

# The surface tables kept per run of slots, against tables with one entry per slot (self-contained, no runtime link).
exe = executable('test_slot_ranges', files('test_slot_ranges.cpp'), win_subsystem : 'console', override_options: ['cpp_std='+dxvk_cpp_std])
test('test_slot_ranges', exe, env: test_env)
tests += exe

alias_target('unit_tests', tests)
