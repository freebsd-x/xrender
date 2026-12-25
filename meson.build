# ── sdk/xrender — 2D rendering subcomponent ───────────────────────────────────
# Included via subdir('sdk/xrender') from the root meson.build.
# Expects the following variables to exist in the parent scope:
#   freetype_dep, harfbuzz_dep, fontconfig_dep, libpng_dep, libjpeg_dep,
#   vulkan_dep, gtest_dep
# Exports:
#   libxrender  — static_library target
#   xrender_dep — declare_dependency wrapping libxrender

# Sources compiled into libfreebsdx-ui (app-facing subset of xrender)
xrender_app_srcs = files(
  'src/display_list.cc',
  'src/font_atlas.cc',
  'src/text_shaper.cc',
  'src/font_manager.cc',
  'src/image_decoder.cc',
  'src/svg_engine.cc',
)

# FreeBSD-X's own icons: drawn from icons/icons.txt into a font that's built in. Their names
# for the code are in shared/icons.h (icon_font --header). xrender_icons comes from
# core/xserver/build_common, whose compositor has it too.

# Include dirs (paths relative to sdk/xrender/)
xrender_inc = include_directories(
  'include',
  '../../include',
  '../../core/xserver/include',
)

libxrender = static_library('xrender',
  xrender_app_srcs, xrender_icons,
  include_directories : xrender_inc,
  dependencies        : [freetype_dep, harfbuzz_dep, fontconfig_dep, libpng_dep, libjpeg_dep, vulkan_dep, dependency('threads')],
)

xrender_dep = declare_dependency(
  link_with           : libxrender,
  include_directories : xrender_inc,
  dependencies        : [freetype_dep, harfbuzz_dep, fontconfig_dep, libpng_dep, libjpeg_dep, vulkan_dep, dependency('threads')],
)

# ── meson unit tests ──────────────────────────────────────────────────────────
# Add new rendering unit tests here as tests/unit/*.cc are created.
if gtest_dep.found()
  # SVG rasterizer — geometry/fill/gradient correctness; guards against the
  # engine regressing back to the old "fill the whole box opaque" placeholder.
  test('xrender svg_engine',
    executable('xrender_svg_engine_test',
      'tests/unit/svg_engine_test.cc',
      include_directories : xrender_inc,
      dependencies        : [gtest_dep, xrender_dep]),
    suite : 'unit')
  # JPEG pictures: colours, orientation, sizes, damaged files.
  test('xrender image_decoder',
    executable('xrender_image_decoder_test',
      'tests/unit/image_decoder_test.cc',
      include_directories : xrender_inc,
      dependencies        : [gtest_dep, xrender_dep]),
    suite : 'unit')
  # The built-in icons; emoji; no signs in the interface that need a font.
  test('xrender icons',
    executable('xrender_icons_test',
      'tests/unit/icons_test.cc',
      include_directories : xrender_inc,
      dependencies        : [gtest_dep, xrender_dep]),
    env   : {'FBX_SOURCE' : meson.project_source_root()},
    suite : 'unit')
  # Draw lists scaled to a HiDPI display.
  test('xrender display_list',
    executable('xrender_display_list_test',
      'tests/unit/display_list_test.cc',
      include_directories : xrender_inc,
      dependencies        : [gtest_dep, xrender_dep]),
    suite : 'unit')
  # Korean text with no Korean font installed: the desktop's own NanumGothic.
  test('xrender bundled font',
    executable('xrender_bundled_font_test',
      'tests/unit/bundled_font_test.cc',
      include_directories : xrender_inc,
      dependencies        : [gtest_dep, xrender_dep]),
    env   : {'FBX_FONT_DIR' : meson.current_source_dir() / 'fonts'},
    suite : 'unit')
  # Glyph distance fields: close to the outline's, quick to make.
  test('xrender font_atlas',
    executable('xrender_font_atlas_test',
      'tests/unit/font_atlas_test.cc',
      include_directories : xrender_inc,
      dependencies        : [gtest_dep, xrender_dep]),
    suite : 'unit')
endif

# A test sheet for fonts, Korean and English (manifest OWN-FONTS.md): not installed, not built
# by default.  ninja -C out sdk/xrender/font_sheet; out/sdk/xrender/font_sheet sheet.png --desktop
executable('font_sheet', 'tools/font_sheet.cc',
  dependencies     : [freetype_dep, harfbuzz_dep, fontconfig_dep, libpng_dep, dependency('iconv')],
  build_by_default : false,
)

# X Hangul, our own Korean font (hangul/README.md): its builder, not built by
# default, and the font not installed or used yet.  ninja -C out sdk/xrender/hangul_font
executable('hangul_font', 'hangul/hangul_font.cc', build_by_default : false)
# And how even its syllables are: hangul_check font.ttf [sheet.png] (hangul/README.md).
executable('hangul_check', 'hangul/hangul_check.cc', dependencies : [freetype_dep, libpng_dep], build_by_default : false)
