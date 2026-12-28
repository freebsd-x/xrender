# ── sdk/xrender — 2D rendering subcomponent ───────────────────────────────────
# Included via subdir('sdk/xrender') from the root meson.build.
# Expects the following variables to exist in the parent scope:
#   freetype_dep, harfbuzz_dep, fontconfig_dep, libpng_dep, libjpeg_dep,
#   vulkan_dep, gtest_dep
# Exports:
#   libxraster, xraster_dep — the CPU rasterizer alone
#   libxrender  — static_library target
#   xrender_dep — declare_dependency wrapping libxrender

# The CPU rasterizer (xrender/raster.h): by itself, with nothing but the standard library
# under it, so the web engine and its tests take it without the rest of xrender.
libxraster = static_library('xraster', 'src/raster.cc',
  include_directories : include_directories('include'),
)
xraster_dep = declare_dependency(link_with : libxraster, include_directories : include_directories('include'))

# Sources compiled into libfbx-ui (app-facing subset of xrender)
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
  link_with           : libxraster,   # (svg_engine.cc draws with it)
  dependencies        : [freetype_dep, harfbuzz_dep, fontconfig_dep, libpng_dep, libjpeg_dep, vulkan_dep, dependency('threads')],
)

xrender_dep = declare_dependency(
  link_with           : [libxrender, libxraster],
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
    env   : {'FBX_SOURCE' : meson.project_source_root()},
    suite : 'unit')
  # The CPU rasterizer: coverage, curves, strokes, gradients, layers.
  test('xrender raster',
    executable('xrender_raster_test',
      'tests/unit/raster_test.cc',
      dependencies : [gtest_dep, xraster_dep]),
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

# X Hangul, our own Korean font with its own Latin (hangul/README.md), made here from its sources
# by its builder: the Light (the desktop's numerals: Clock, Weather, Calculator), the Regular and
# the Bold. Used when the person chooses it (Settings > Appearance), for Korean text or for all
# the desktop's text; installed in share/freebsdx/x-hangul, its own folder (font_manager.cc says
# why). Made again only when the sources or the builder change.
hangul_font = executable('hangul_font', 'hangul/hangul_font.cc', native : true, build_by_default : false)
x_hangul = []
foreach w : [['Light', '300'], ['Regular', '400'], ['Bold', '700']]
  x_hangul += custom_target('XHangul-' + w[0],
    input            : ['hangul/hangul.txt', 'hangul/latin.txt'],
    output           : 'XHangul-' + w[0] + '.ttf',
    command          : [hangul_font, '@INPUT0@', '@OUTPUT@', '--weight=' + w[1], '--latin=@INPUT1@'],
    build_by_default : true,
    install          : true,
    install_dir      : get_option('datadir') / 'freebsdx' / 'x-hangul')
endforeach
# X Hangul Mono, for a terminal and code: asked for by name (FontManager::kXHangulMono), in the
# same folder. +9 MB.
foreach w : [['Regular', '400'], ['Bold', '700']]
  x_hangul += custom_target('XHangulMono-' + w[0],
    # (latin-mono.txt: read by the builder itself, beside latin.txt)
    input            : ['hangul/hangul.txt', 'hangul/latin.txt', 'hangul/latin-mono.txt'],
    output           : 'XHangulMono-' + w[0] + '.ttf',
    command          : [hangul_font, '@INPUT0@', '@OUTPUT@', '--weight=' + w[1], '--latin=@INPUT1@', '--mono'],
    build_by_default : true,
    install          : true,
    install_dir      : get_option('datadir') / 'freebsdx' / 'x-hangul')
endforeach
# X Hangul Round and Serif, its other two styles (Settings > Appearance). +17 MB.
foreach s : [['Round', '--round'], ['Serif', '--serif']]
  foreach w : [['Regular', '400'], ['Bold', '700']]
    x_hangul += custom_target('XHangul' + s[0] + '-' + w[0],
      input            : ['hangul/hangul.txt', 'hangul/latin.txt'],
      output           : 'XHangul' + s[0] + '-' + w[0] + '.ttf',
      command          : [hangul_font, '@INPUT0@', '@OUTPUT@', '--weight=' + w[1], '--latin=@INPUT1@', s[1]],
      build_by_default : true,
      install          : true,
      install_dir      : get_option('datadir') / 'freebsdx' / 'x-hangul')
  endforeach
endforeach
install_data('hangul/OFL.txt', install_dir : get_option('datadir') / 'freebsdx' / 'x-hangul')
if gtest_dep.found()
  # The desktop's font as chosen (Settings > Appearance): X Hangul, found; not found; not chosen.
  x_hangul_choice_test = executable('xrender_x_hangul_choice_test', 'tests/unit/x_hangul_choice_test.cc',
    include_directories : xrender_inc,
    dependencies        : [gtest_dep, xrender_dep])
  foreach c : ['found', 'missing', 'none', 'all', 'round', 'serif', 'partial']
    test('xrender x hangul ' + c, x_hangul_choice_test,
      env     : {'FBX_FONT_DIR' : meson.current_source_dir() / 'fonts', 'FBX_TEST_CHOICE' : c,
                 'FBX_XHANGUL_DIR' : meson.current_build_dir()},
      depends : x_hangul,
      suite   : 'unit')
  endforeach
endif
# And how even its syllables are: hangul_check font.ttf [sheet.png] (hangul/README.md).
executable('hangul_check', 'hangul/hangul_check.cc', dependencies : [freetype_dep, libpng_dep], build_by_default : false)
