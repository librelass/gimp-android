#!/usr/bin/env bash
# Non-destructive, idempotent Android 16 patchset for GIMP 3.2.8 (applied inside third_party/gimp-3.2.8)
set -euo pipefail
source "$(dirname "$0")/env.sh"

python3 - "$GIMP_SRC" <<'PYEOF'
import pathlib, sys

src = pathlib.Path(sys.argv[1])

def patch_once(rel_path: str, marker: str, old: str, new: str):
    p = src / rel_path
    text = p.read_text(encoding="utf-8")
    if marker in text:
        print(f"[SKIP] Already patched: {rel_path} ({marker})")
        return
    if old not in text:
        raise RuntimeError(f"Expected snippet not found in {rel_path} for {marker}")
    p.write_text(text.replace(old, new, 1), encoding="utf-8")
    print(f"[OK]   Patched: {rel_path} ({marker})")

# 1. meson.build: recognize Android as Linux/POSIX platform
patch_once(
    "meson.build",
    "platform_android",
    "platform_linux = (\n  host_os.contains('linux')\n)",
    "platform_android = (\n  host_os.contains('android')\n)\n\nplatform_linux = (\n  host_os.contains('linux') or platform_android\n)"
)

# 2. meson.build: make gobject-introspection optional when cross-compiling without GIR
patch_once(
    "meson.build",
    "# ANDROID_PATCH_GI",
    "gi                = dependency('gobject-introspection-1.0')",
    "# ANDROID_PATCH_GI\ngi                = dependency('gobject-introspection-1.0', required: not platform_android)"
)

# 3. meson.build: skip cc.run() libthai check when cross-compiling
patch_once(
    "meson.build",
    "# ANDROID_PATCH_LIBTHAI",
    "if cc.run('''\n  #include <pango/pango.h>",
    "# ANDROID_PATCH_LIBTHAI\nif meson.can_run_host_binaries() and cc.run('''\n  #include <pango/pango.h>"
)

# 4. meson.build: make poppler optional for initial Android APK
patch_once(
    "meson.build",
    "# ANDROID_PATCH_POPPLER",
    """poppler = [
  dependency('poppler-glib', version: '>='+poppler_minver),
  dependency('poppler-data', version: '>='+poppler_data_minver),
]""",
    """# ANDROID_PATCH_POPPLER
poppler_glib_dep = dependency('poppler-glib', version: '>='+poppler_minver, required: not platform_android)
poppler_data_dep = dependency('poppler-data', version: '>='+poppler_data_minver, required: not platform_android)
have_poppler = poppler_glib_dep.found() and poppler_data_dep.found()
poppler = have_poppler ? [ poppler_glib_dep, poppler_data_dep ] : []"""
)

# 5. plug-ins/common/meson.build: gate file-pdf-load & file-pdf-export on have_poppler
patch_once(
    "plug-ins/common/meson.build",
    "# ANDROID_PATCH_PDF",
    """  { 'name': 'file-pdf-load',
    'deps': [ poppler ],
  },""",
    """  # ANDROID_PATCH_PDF (file-pdf-load conditionally added below when have_poppler)"""
)
patch_once(
    "plug-ins/common/meson.build",
    "# ANDROID_PATCH_PDF_ADD",
    """if cairopdf.found()
  common_plugins_list += { 'name': 'file-pdf-export',
    'deps': [ poppler, cairopdf ],
  }
endif""",
    """# ANDROID_PATCH_PDF_ADD
if have_poppler
  common_plugins_list += { 'name': 'file-pdf-load',
    'deps': [ poppler ],
  }
endif

if cairopdf.found() and have_poppler
  common_plugins_list += { 'name': 'file-pdf-export',
    'deps': [ poppler, cairopdf ],
  }
endif"""
)

# 6. meson.build: allow plain host python3 (no host PyGObject/GExiv2) when building for Android
patch_once(
    "meson.build",
    "# ANDROID_PATCH_PYTHON",
    """if not python.found() or not python.language_version().version_compare('>=' + python3_minver)
  error('No suitable Python installation (with cairo and gi modules) found. Minimum supported version: @0@'.format(python3_minver))
endif
message('Found Python @0@'.format(python.language_version()))

if pygobject_found.returncode() != 0 or not pygobject_found.stdout().strip().version_compare('>=' + pygobject_minver) or not pygobject_gexiv2_found
  error('No suitable PyGObject (with GExiv2 submodule) found. Minimum supported version: @0@'.format(pygobject_minver))
endif""",
    """# ANDROID_PATCH_PYTHON
if platform_android and (not python.found() or not python.language_version().version_compare('>=' + python3_minver))
  python = pythonmod.find_installation('python3', required: true)
endif
if not python.found() or not python.language_version().version_compare('>=' + python3_minver)
  error('No suitable Python installation (with cairo and gi modules) found. Minimum supported version: @0@'.format(python3_minver))
endif
message('Found Python @0@'.format(python.language_version()))

if not platform_android and (pygobject_found.returncode() != 0 or not pygobject_found.stdout().strip().version_compare('>=' + pygobject_minver) or not pygobject_gexiv2_found)
  error('No suitable PyGObject (with GExiv2 submodule) found. Minimum supported version: @0@'.format(pygobject_minver))
endif"""
)

# 7. meson.build: don't require native gimp-3.2 installed when cross-compiling for Android
patch_once(
    "meson.build",
    "# ANDROID_PATCH_NATIVE_GIMP",
    """  if not native_gimp_exe.found()
    error('When cross-compiling, the build requires either an exe_wrapper or a native GIMP installed (@0@ or @1@).'.format(gimpconsole_exe_name, gimpmain_exe_name))
  endif

  gimp_run_env.set('GIMP_SELF_IN_BUILD', native_gimp_exe.full_path())""",
    """  # ANDROID_PATCH_NATIVE_GIMP
  if not native_gimp_exe.found()
    if platform_android
      warning('Android cross-build: skipping in-build splash/icon generation requiring native GIMP.')
    else
      error('When cross-compiling, the build requires either an exe_wrapper or a native GIMP installed (@0@ or @1@).'.format(gimpconsole_exe_name, gimpmain_exe_name))
    endif
  else
    gimp_run_env.set('GIMP_SELF_IN_BUILD', native_gimp_exe.full_path())
  endif"""
)

# 8. meson.build: skip gimp-data/images/ and tests when cross-compiling for Android without native gimp
patch_once(
    "meson.build",
    "# ANDROID_PATCH_DATA_IMAGES",
    "subdir('gimp-data/images/')",
    "# ANDROID_PATCH_DATA_IMAGES\nif not platform_android\n  subdir('gimp-data/images/')\nendif"
)

# 9. app/plug-in/gimppluginmanager-restore.c: Android 16 flat nativeLibraryDir plug-in discovery (libgimp_plugin_*.so)
patch_once(
    "app/plug-in/gimppluginmanager-restore.c",
    "ANDROID_PATCH_FLAT_PLUGINS",
    """          else if (gimp_file_is_executable (child))
            {
              if (g_getenv ("GIMP_TESTING_PLUGINDIRS"))
                {
                  gimp_plug_in_manager_add_from_file (manager, child,
                                                      gimp_plug_in_manager_get_file_time (info));
                }
              else
                {
                  g_printerr (_("Skipping potential plug-in '%s': "
                                "plug-ins must be installed in subdirectories.\\n"),
                              g_file_peek_path (child));
                }
            }""",
    """          else if (gimp_file_is_executable (child))
            {
              /* ANDROID_PATCH_FLAT_PLUGINS */
              const gchar *child_name = g_file_info_get_name (info);
              if (g_getenv ("GIMP_TESTING_PLUGINDIRS") ||
                  (g_getenv ("GIMP3_ANDROID_PLUGINDIR") &&
                   g_str_has_prefix (child_name, "libgimp_plugin_") &&
                   g_str_has_suffix (child_name, ".so")))
                {
                  gimp_plug_in_manager_add_from_file (manager, child,
                                                      gimp_plug_in_manager_get_file_time (info));
                }
              else if (! g_getenv ("GIMP3_ANDROID_PLUGINDIR"))
                {
                  g_printerr (_("Skipping potential plug-in '%s': "
                                "plug-ins must be installed in subdirectories.\\n"),
                              g_file_peek_path (child));
                }
            }"""
)

# 10. meson.build: g-ir-compiler and shared-mime-info are not required on Android cross-builds
patch_once(
    "meson.build",
    "# ANDROID_PATCH_GIR_COMPILER",
    "g_ir_compiler = find_program('g-ir-compiler')",
    "# ANDROID_PATCH_GIR_COMPILER\ng_ir_compiler = find_program('g-ir-compiler', required: not platform_android)"
)
patch_once(
    "meson.build",
    "# ANDROID_PATCH_SHARED_MIME",
    "  if platform_windows\n    if meson.is_cross_build()",
    "  # ANDROID_PATCH_SHARED_MIME\n  if platform_windows or platform_android\n    if meson.is_cross_build()"
)

# 11. meson.build: Android NDK <execinfo.h> only exposes backtrace() on API >= 33
patch_once(
    "meson.build",
    "# ANDROID_PATCH_EXECINFO",
    "have_execinfo_h = opt_execinfo.found() or cc.has_header('execinfo.h')",
    "# ANDROID_PATCH_EXECINFO\nhave_execinfo_h = (not platform_android) and (opt_execinfo.found() or cc.has_header('execinfo.h'))"
)

# 12. gimp-data/meson.build & gimp-data/tools/meson.build: use host colorsvg2png script on Android cross-builds
patch_once(
    "gimp-data/meson.build",
    "# ANDROID_PATCH_COLORSVG",
    """native_glib_minver = '2.2.0'
native_glib = dependency('glib-2.0',    version: '>='+native_glib_minver, native: true)
native_rsvg = dependency('librsvg-2.0', version: '>='+rsvg_minver, native: true)""",
    """# ANDROID_PATCH_COLORSVG
if not platform_android
  native_glib_minver = '2.2.0'
  native_glib = dependency('glib-2.0',    version: '>='+native_glib_minver, native: true)
  native_rsvg = dependency('librsvg-2.0', version: '>='+rsvg_minver, native: true)
endif"""
)
patch_once(
    "gimp-data/tools/meson.build",
    "# ANDROID_PATCH_COLORSVG_TOOL",
    "colorsvg2png = executable('colorsvg2png',",
    """# ANDROID_PATCH_COLORSVG_TOOL
if platform_android
  colorsvg2png = find_program('colorsvg2png')
else
colorsvg2png = executable('colorsvg2png',"""
)
patch_once(
    "gimp-data/tools/meson.build",
    "# ANDROID_PATCH_COLORSVG_END",
    "  install: false,\n)",
    "  install: false,\n)\nendif # ANDROID_PATCH_COLORSVG_END"
)

# 13. app/meson.build: Android Bionic puts iconv in libiconv instead of libc
patch_once(
    "app/meson.build",
    "# ANDROID_PATCH_ICONV",
    "if platform_osx\n  link_args += osx_ldflags\nendif",
    "# ANDROID_PATCH_ICONV\nif platform_android\n  link_args += ['-liconv']\nendif\n\nif platform_osx\n  link_args += osx_ldflags\nendif"
)

# 14. meson.build: ld.lld --no-undefined on Android needs explicit -lm and -liconv (pruned by --as-needed)
patch_once(
    "meson.build",
    "# ANDROID_PATCH_LINK_LIBS",
    "add_project_link_arguments(linker_args, language: [ 'c', 'cpp' ])",
    "# ANDROID_PATCH_LINK_LIBS\nif platform_android\n  linker_args += ['-lm', '-liconv']\nendif\nadd_project_link_arguments(linker_args, language: [ 'c', 'cpp' ])"
)

# 15. plug-ins/script-fu: enable Script-Fu & interpreter on Android using libgimp GEnumClass (no GIR needed)
patch_once(
    "plug-ins/script-fu/meson.build",
    "or platform_android",
    "if not meson.is_cross_build()",
    "if not meson.is_cross_build() or platform_android"
)
patch_once(
    "plug-ins/script-fu/meson.build",
    "if not meson.is_cross_build()\n    # Ugly trick",
    """  # Ugly trick to add executables to plugin_custom_targets list (see root meson.build)
  plugin_custom_targets += custom_target('dummy-' + plugin_name,
                input: plugin_exe,
                output: 'dummy-' + plugin_name + '.dummy',
                command: [python, '-c',
                          'open("@OUTPUT@", "w").write("Nice. I was built before calling in-build-gimp.py\\\\n")'],
                build_by_default: true)""",
    """  if not meson.is_cross_build()
    # Ugly trick to add executables to plugin_custom_targets list (see root meson.build)
    plugin_custom_targets += custom_target('dummy-' + plugin_name,
                  input: plugin_exe,
                  output: 'dummy-' + plugin_name + '.dummy',
                  command: [python, '-c',
                            'open("@OUTPUT@", "w").write("Nice. I was built before calling in-build-gimp.py\\\\n")'],
                  build_by_default: true)
  endif"""
)
patch_once(
    "plug-ins/script-fu/interpreter/meson.build",
    "or platform_android",
    "if not meson.is_cross_build()",
    "if not meson.is_cross_build() or platform_android"
)
patch_once(
    "plug-ins/script-fu/interpreter/meson.build",
    "if not meson.is_cross_build()\n    # Ugly trick",
    """  # Ugly trick to add executables to plugin_custom_targets list (see root meson.build)
  plugin_custom_targets += custom_target('dummy-' + plugin_name,
              input: plugin_exe,
              output: 'dummy-' + plugin_name + '.dummy',
              command: [python, '-c',
                        'open("@OUTPUT@", "w").write("Nice. I was built before calling in-build-gimp.py\\\\n")'],
              build_by_default: true)""",
    """  if not meson.is_cross_build()
    # Ugly trick to add executables to plugin_custom_targets list (see root meson.build)
    plugin_custom_targets += custom_target('dummy-' + plugin_name,
                input: plugin_exe,
                output: 'dummy-' + plugin_name + '.dummy',
                command: [python, '-c',
                          'open("@OUTPUT@", "w").write("Nice. I was built before calling in-build-gimp.py\\\\n")'],
                build_by_default: true)
  endif"""
)
patch_once(
    "plug-ins/script-fu/libscriptfu/scheme-wrapper.c",
    "ANDROID_PATCH_SCRIPTFU_NO_GI",
    "#include <girepository.h>",
    "#ifndef __ANDROID__\n#include <girepository.h>\n#endif"
)
patch_once(
    "plug-ins/script-fu/libscriptfu/scheme-wrapper.c",
    "ts_init_enums_android",
    """static void     ts_init_constants                                 (scheme              *sc,
                                                                   GIRepository        *repo);
static void     ts_init_enums                                     (scheme              *sc,
                                                                   GIRepository        *repo,
                                                                   const char          *namespace);""",
    """#ifndef __ANDROID__
static void     ts_init_constants                                 (scheme              *sc,
                                                                   GIRepository        *repo);
static void     ts_init_enums                                     (scheme              *sc,
                                                                   GIRepository        *repo,
                                                                   const char          *namespace);
#else
/* ANDROID_PATCH_SCRIPTFU_NO_GI */
static void     ts_init_constants                                 (scheme              *sc,
                                                                   gpointer             repo);
static void     ts_init_enums_android                             (scheme              *sc);
#endif"""
)
patch_once(
    "plug-ins/script-fu/libscriptfu/scheme-wrapper.c",
    "gimp_enums_init ();",
    """void
tinyscheme_init (GList    *path,
                 gboolean  register_scripts)
{
  GIRepository *repo;
  GITypelib    *typelib;
  GError       *error = NULL;

  /* init the interpreter */
  if (! scheme_init (&sc))
    {
      g_warning ("Could not initialize TinyScheme!");
      return;
    }

  scheme_set_input_port_file (&sc, stdin);
  scheme_set_output_port_file (&sc, stdout);
  ts_register_output_func (ts_stdout_output_func, NULL);

  /* Initialize the TinyScheme extensions */
  init_ftx (&sc);
  script_fu_regex_init (&sc);

  /* Fetch the typelib */
  repo = g_irepository_get_default ();
  typelib = g_irepository_require (repo, "Gimp", NULL, 0, &error);
  if (!typelib)
    {
      g_warning ("%s", error->message);
      g_clear_error (&error);
      return;
    }
  typelib = g_irepository_require (repo, "GimpUi", NULL, 0, &error);
  if (!typelib)
    {
      g_warning ("%s", error->message);
      g_clear_error (&error);
      return;
    }

  /* register in the interpreter the gimp functions and types. */
  ts_init_constants (&sc, repo);""",
    """void
tinyscheme_init (GList    *path,
                 gboolean  register_scripts)
{
#ifndef __ANDROID__
  GIRepository *repo;
  GITypelib    *typelib;
  GError       *error = NULL;
#endif

  /* init the interpreter */
  if (! scheme_init (&sc))
    {
      g_warning ("Could not initialize TinyScheme!");
      return;
    }

  scheme_set_input_port_file (&sc, stdin);
  scheme_set_output_port_file (&sc, stdout);
  ts_register_output_func (ts_stdout_output_func, NULL);

  /* Initialize the TinyScheme extensions */
  init_ftx (&sc);
  script_fu_regex_init (&sc);

#ifndef __ANDROID__
  /* Fetch the typelib */
  repo = g_irepository_get_default ();
  typelib = g_irepository_require (repo, "Gimp", NULL, 0, &error);
  if (!typelib)
    {
      g_warning ("%s", error->message);
      g_clear_error (&error);
      return;
    }
  typelib = g_irepository_require (repo, "GimpUi", NULL, 0, &error);
  if (!typelib)
    {
      g_warning ("%s", error->message);
      g_clear_error (&error);
      return;
    }

  /* register in the interpreter the gimp functions and types. */
  ts_init_constants (&sc, repo);
#else
  gimp_enums_init ();
  ts_init_constants (&sc, NULL);
#endif"""
)
patch_once(
    "plug-ins/script-fu/libscriptfu/scheme-wrapper.c",
    "ts_init_enums_android (sc);",
    """static void
ts_init_constants (scheme       *sc,
                   GIRepository *repo)
{
  ts_define_constant_string (sc, "gimp-directory",         gimp_directory ());
  ts_define_constant_string (sc, "gimp-data-directory",    gimp_data_directory ());
  ts_define_constant_string (sc, "gimp-plug-in-directory", gimp_plug_in_directory ());
  ts_define_constant_string (sc, "gimp-locale-directory",  gimp_locale_directory ());
  ts_define_constant_string (sc, "gimp-sysconf-directory", gimp_sysconf_directory ());

  {
    gchar *path;

    path = script_fu_sys_init_directory ();
    ts_define_constant_string (sc, "script-fu-sys-init-directory", path);
    g_free (path);
    path = script_fu_user_init_directory ();
    ts_define_constant_string (sc, "script-fu-user-init-directory", path);
    g_free (path);
  }

  ts_init_enums (sc, repo, "Gimp");
  ts_init_enums (sc, repo, "GimpUi");
  ts_init_enums (sc, repo, "Gegl");""",
    """static void
ts_init_constants (scheme       *sc,
#ifndef __ANDROID__
                   GIRepository *repo)
#else
                   gpointer      repo)
#endif
{
  ts_define_constant_string (sc, "gimp-directory",         gimp_directory ());
  ts_define_constant_string (sc, "gimp-data-directory",    gimp_data_directory ());
  ts_define_constant_string (sc, "gimp-plug-in-directory", gimp_plug_in_directory ());
  ts_define_constant_string (sc, "gimp-locale-directory",  gimp_locale_directory ());
  ts_define_constant_string (sc, "gimp-sysconf-directory", gimp_sysconf_directory ());

  {
    gchar *path;

    path = script_fu_sys_init_directory ();
    ts_define_constant_string (sc, "script-fu-sys-init-directory", path);
    g_free (path);
    path = script_fu_user_init_directory ();
    ts_define_constant_string (sc, "script-fu-user-init-directory", path);
    g_free (path);
  }

#ifndef __ANDROID__
  ts_init_enums (sc, repo, "Gimp");
  ts_init_enums (sc, repo, "GimpUi");
  ts_init_enums (sc, repo, "Gegl");
#else
  (void) repo;
  ts_init_enums_android (sc);
#endif"""
)
patch_once(
    "plug-ins/script-fu/libscriptfu/scheme-wrapper.c",
    "ts_define_enum_gtype_android",
    """static void
ts_init_enum (scheme     *sc,
              GIEnumInfo *info,
              const char *namespace)
{
  int n_values;

  n_values = g_enum_info_get_n_values ((GIEnumInfo *) info);
  for (int j = 0; j < n_values; j++)
    {
      GIValueInfo *value_info;
      const char  *c_identifier;
      char        *scheme_name;
      int         int_value;
      pointer     symbol;

      value_info = g_enum_info_get_value (info, j);

      /* Get name & value. Normally, we would use the actual name of the
       * GIBaseInfo here, but that would break bw-compatibility */
      c_identifier = g_base_info_get_attribute ((GIBaseInfo *) value_info, "c:identifier");
      if (c_identifier == NULL)
        {
          g_warning ("Problem in the GIR file: enum value without \\"c:identifier\\"!");
          g_base_info_unref ((GIBaseInfo *) value_info);
          continue;
        }

      /* Scheme-ify the name */
      if (g_strcmp0 (namespace, "Gimp") == 0 ||
          g_strcmp0 (namespace, "GimpUi") == 0)
        {
          /* Skip the GIMP prefix for GIMP enums */
          if (g_str_has_prefix (c_identifier, "GIMP_"))
            c_identifier += strlen ("GIMP_");
        }
      else
        {
          /* Other namespaces: skip non-prefixed symbols, to prevent clashes */
          if (g_ascii_strncasecmp (c_identifier, namespace, strlen (namespace)) != 0)
            {
              g_base_info_unref ((GIBaseInfo *) value_info);
              continue;
            }
        }
      scheme_name = g_strdelimit (g_strdup (c_identifier), "_", '-');
      int_value = g_value_info_get_value (value_info);

      /* Register the symbol */
      symbol = sc->vptr->mk_symbol (sc, scheme_name);
      sc->vptr->scheme_define (sc, sc->global_env, symbol,
                               sc->vptr->mk_integer (sc, int_value));
      sc->vptr->setimmutable (symbol);

      g_free (scheme_name);
      g_base_info_unref ((GIBaseInfo *) value_info);
    }
}

static void
ts_init_enums (scheme       *sc,
               GIRepository *repo,
               const char   *namespace)
{
  int i, n_infos;

  n_infos = g_irepository_get_n_infos (repo, namespace);
  for (i = 0; i < n_infos; i++)
    {
      GIBaseInfo *info;

      info = g_irepository_get_info (repo, namespace, i);
      if (GI_IS_ENUM_INFO (info))
        {
          ts_init_enum (sc, (GIEnumInfo *) info, namespace);
        }

      g_base_info_unref (info);
    }
}""",
    """#ifndef __ANDROID__
static void
ts_init_enum (scheme     *sc,
              GIEnumInfo *info,
              const char *namespace)
{
  int n_values;

  n_values = g_enum_info_get_n_values ((GIEnumInfo *) info);
  for (int j = 0; j < n_values; j++)
    {
      GIValueInfo *value_info;
      const char  *c_identifier;
      char        *scheme_name;
      int         int_value;
      pointer     symbol;

      value_info = g_enum_info_get_value (info, j);

      /* Get name & value. Normally, we would use the actual name of the
       * GIBaseInfo here, but that would break bw-compatibility */
      c_identifier = g_base_info_get_attribute ((GIBaseInfo *) value_info, "c:identifier");
      if (c_identifier == NULL)
        {
          g_warning ("Problem in the GIR file: enum value without \\"c:identifier\\"!");
          g_base_info_unref ((GIBaseInfo *) value_info);
          continue;
        }

      /* Scheme-ify the name */
      if (g_strcmp0 (namespace, "Gimp") == 0 ||
          g_strcmp0 (namespace, "GimpUi") == 0)
        {
          /* Skip the GIMP prefix for GIMP enums */
          if (g_str_has_prefix (c_identifier, "GIMP_"))
            c_identifier += strlen ("GIMP_");
        }
      else
        {
          /* Other namespaces: skip non-prefixed symbols, to prevent clashes */
          if (g_ascii_strncasecmp (c_identifier, namespace, strlen (namespace)) != 0)
            {
              g_base_info_unref ((GIBaseInfo *) value_info);
              continue;
            }
        }
      scheme_name = g_strdelimit (g_strdup (c_identifier), "_", '-');
      int_value = g_value_info_get_value (value_info);

      /* Register the symbol */
      symbol = sc->vptr->mk_symbol (sc, scheme_name);
      sc->vptr->scheme_define (sc, sc->global_env, symbol,
                               sc->vptr->mk_integer (sc, int_value));
      sc->vptr->setimmutable (symbol);

      g_free (scheme_name);
      g_base_info_unref ((GIBaseInfo *) value_info);
    }
}

static void
ts_init_enums (scheme       *sc,
               GIRepository *repo,
               const char   *namespace)
{
  int i, n_infos;

  n_infos = g_irepository_get_n_infos (repo, namespace);
  for (i = 0; i < n_infos; i++)
    {
      GIBaseInfo *info;

      info = g_irepository_get_info (repo, namespace, i);
      if (GI_IS_ENUM_INFO (info))
        {
          ts_init_enum (sc, (GIEnumInfo *) info, namespace);
        }

      g_base_info_unref (info);
    }
}
#else
static void
ts_define_enum_gtype_android (scheme   *sc,
                              GType     gtype,
                              gboolean  strip_gimp_prefix)
{
  if (G_TYPE_IS_ENUM (gtype))
    {
      GEnumClass *ec = g_type_class_ref (gtype);
      for (guint j = 0; j < ec->n_values; j++)
        {
          const gchar *c_id = ec->values[j].value_name;
          gchar       *scheme_name;
          pointer      symbol;

          if (! c_id || ! c_id[0])
            continue;
          if (strip_gimp_prefix && g_str_has_prefix (c_id, "GIMP_"))
            c_id += 5;
          scheme_name = g_strdelimit (g_strdup (c_id), "_", '-');
          symbol = sc->vptr->mk_symbol (sc, scheme_name);
          sc->vptr->scheme_define (sc, sc->global_env, symbol,
                                   sc->vptr->mk_integer (sc, ec->values[j].value));
          sc->vptr->setimmutable (symbol);
          g_free (scheme_name);
        }
      g_type_class_unref (ec);
    }
}

static void
ts_init_enums_android (scheme *sc)
{
  gint          n_types = 0;
  const gchar **type_names = gimp_enums_get_type_names (&n_types);
  guint         n_children = 0;
  GType        *children;

  for (gint i = 0; i < n_types; i++)
    {
      GType gtype = g_type_from_name (type_names[i]);
      if (gtype != G_TYPE_INVALID)
        ts_define_enum_gtype_android (sc, gtype, TRUE);
    }

  children = g_type_children (G_TYPE_ENUM, &n_children);
  for (guint i = 0; i < n_children; i++)
    {
      const gchar *name = g_type_name (children[i]);
      if (! name)
        continue;
      if (g_str_has_prefix (name, "Gimp"))
        ts_define_enum_gtype_android (sc, children[i], TRUE);
      else if (g_str_has_prefix (name, "Gegl"))
        ts_define_enum_gtype_android (sc, children[i], FALSE);
    }
  g_free (children);
}
#endif"""
)

# 16. meson.build: skip manpage docs (calls in-build-gimp.py --dump-gimprc-manpage) on Android cross-builds
patch_once(
    "meson.build",
    "# ANDROID_PATCH_DOCS",
    "subdir('docs')\nsubdir('devel-docs')",
    "# ANDROID_PATCH_DOCS\nif not platform_android\n  subdir('docs')\n  subdir('devel-docs')\nendif"
)

# 17. libgimpmodule/gimpmoduledb.c: Android 16 flat nativeLibraryDir module filtering (libgimp_mod_*.so)
patch_once(
    "libgimpmodule/gimpmoduledb.c",
    "ANDROID_PATCH_FLAT_MODULES",
    """         if (file_type == G_FILE_TYPE_REGULAR &&
             ! g_file_info_get_attribute_boolean (info, G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN))
            {
              GFile *child = g_file_enumerator_get_child (enumerator, info);

              gimp_module_db_load_module (db, child);""",
    """         /* ANDROID_PATCH_FLAT_MODULES */
         if (file_type == G_FILE_TYPE_REGULAR &&
             ! g_file_info_get_attribute_boolean (info, G_FILE_ATTRIBUTE_STANDARD_IS_HIDDEN))
            {
              const gchar *mod_name = g_file_info_get_name (info);
              if (g_getenv ("GIMP3_ANDROID_PLUGINDIR") &&
                  (! g_str_has_prefix (mod_name, "libgimp_mod_") ||
                   ! g_str_has_suffix (mod_name, ".so")))
                {
                  g_object_unref (info);
                  continue;
                }
              GFile *child = g_file_enumerator_get_child (enumerator, info);

              gimp_module_db_load_module (db, child);"""
)

# 18. app/gui/gui-unique.c: Android Unix domain socket listener ($XDG_RUNTIME_DIR/gimp-open.sock)
#     so Android SAF Open and VIEW/EDIT intents open directly inside the running GIMP window.
patch_once(
    "app/gui/gui-unique.c",
    "ANDROID_PATCH_UNIQUE_SOCKET",
    """#ifdef GDK_WINDOWING_QUARTZ
#import <AppKit/AppKit.h>
#endif""",
    """#ifdef GDK_WINDOWING_QUARTZ
#import <AppKit/AppKit.h>
#endif

#ifdef __ANDROID__
#include <errno.h>
#include <fcntl.h>
#include <glib-unix.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif"""
)
patch_once(
    "app/gui/gui-unique.c",
    "gui_unique_android_init (Gimp *gimp);",
    """static Gimp                   *unique_gimp                            = NULL;
static GimpAppleEventHandler  *event_handler                          = NULL;
static void                  (^themeChangeHandler) (NSNotification *) = NULL;

#else""",
    """static Gimp                   *unique_gimp                            = NULL;
static GimpAppleEventHandler  *event_handler                          = NULL;
static void                  (^themeChangeHandler) (NSNotification *) = NULL;

#elif defined (__ANDROID__)

/* ANDROID_PATCH_UNIQUE_SOCKET */
static void  gui_unique_android_init (Gimp *gimp);
static void  gui_unique_android_exit (void);

static Gimp  *unique_gimp       = NULL;
static gint   android_sock_fd   = -1;
static guint  android_watch_id  = 0;
static gchar *android_sock_path = NULL;

#else"""
)
patch_once(
    "app/gui/gui-unique.c",
    "gui_unique_android_init (gimp);",
    """#elif defined (GDK_WINDOWING_QUARTZ)
  gui_unique_quartz_init (gimp);
#else
  gui_dbus_service_init (gimp);""",
    """#elif defined (GDK_WINDOWING_QUARTZ)
  gui_unique_quartz_init (gimp);
#elif defined (__ANDROID__)
  gui_unique_android_init (gimp);
#else
  gui_dbus_service_init (gimp);"""
)
patch_once(
    "app/gui/gui-unique.c",
    "gui_unique_android_exit ();",
    """#elif defined (GDK_WINDOWING_QUARTZ)
  gui_unique_quartz_exit ();
#else
  gui_dbus_service_exit ();""",
    """#elif defined (GDK_WINDOWING_QUARTZ)
  gui_unique_quartz_exit ();
#elif defined (__ANDROID__)
  gui_unique_android_exit ();
#else
  gui_dbus_service_exit ();"""
)
patch_once(
    "app/gui/gui-unique.c",
    "gui_unique_android_accept_cb",
    """  gimp_ui_manager_activate_action (ui_manager, "file", "file-quit");

  return FALSE;
}

#else

static void
gui_dbus_bus_acquired (GDBusConnection *connection,""",
    """  gimp_ui_manager_activate_action (ui_manager, "file", "file-quit");

  return FALSE;
}

#elif defined (__ANDROID__)

static gboolean
gui_unique_android_idle_open (gpointer user_data)
{
  GFile *file = G_FILE (user_data);

  if (! unique_gimp)
    {
      g_object_unref (file);
      return G_SOURCE_REMOVE;
    }

  if (! gimp_is_restored (unique_gimp))
    return G_SOURCE_CONTINUE;

  file_open_from_command_line (unique_gimp, file, FALSE, NULL);
  g_object_unref (file);
  return G_SOURCE_REMOVE;
}

static gboolean
gui_unique_android_accept_cb (gint         fd,
                              GIOCondition condition,
                              gpointer     user_data)
{
  gint client_fd;

  while ((client_fd = accept (fd, NULL, NULL)) >= 0)
    {
      gchar   buf[4096];
      ssize_t total = 0;
      ssize_t n;

      while (total < (ssize_t) (sizeof (buf) - 1) &&
             (n = read (client_fd, buf + total, sizeof (buf) - 1 - total)) > 0)
        {
          total += n;
        }
      close (client_fd);
      buf[total] = '\\0';

      if (total > 0 && unique_gimp)
        {
          gchar **lines = g_strsplit (buf, "\\n", -1);
          for (gint i = 0; lines && lines[i]; i++)
            {
              g_strstrip (lines[i]);
              if (lines[i][0] != '\\0')
                {
                  GFile *file = g_file_new_for_path (lines[i]);
                  g_timeout_add (50, gui_unique_android_idle_open, file);
                }
            }
          g_strfreev (lines);
        }
    }

  return G_SOURCE_CONTINUE;
}

static void
gui_unique_android_init (Gimp *gimp)
{
  const gchar        *rt;
  struct sockaddr_un  addr;

  g_return_if_fail (GIMP_IS_GIMP (gimp));
  g_return_if_fail (unique_gimp == NULL);

  unique_gimp = gimp;

  rt = g_getenv ("XDG_RUNTIME_DIR");
  if (! rt || ! rt[0])
    return;

  android_sock_path = g_build_filename (rt, "gimp-open.sock", NULL);
  unlink (android_sock_path);

  android_sock_fd = socket (AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (android_sock_fd < 0)
    return;

  memset (&addr, 0, sizeof (addr));
  addr.sun_family = AF_UNIX;
  g_strlcpy (addr.sun_path, android_sock_path, sizeof (addr.sun_path));

  if (bind (android_sock_fd, (struct sockaddr *) &addr, sizeof (addr)) != 0 ||
      listen (android_sock_fd, 8) != 0)
    {
      close (android_sock_fd);
      android_sock_fd = -1;
      return;
    }

  android_watch_id = g_unix_fd_add (android_sock_fd, G_IO_IN,
                                    gui_unique_android_accept_cb, NULL);
}

static void
gui_unique_android_exit (void)
{
  if (android_watch_id)
    {
      g_source_remove (android_watch_id);
      android_watch_id = 0;
    }
  if (android_sock_fd >= 0)
    {
      close (android_sock_fd);
      android_sock_fd = -1;
    }
  if (android_sock_path)
    {
      unlink (android_sock_path);
      g_clear_pointer (&android_sock_path, g_free);
    }
  unique_gimp = NULL;
}

#else

static void
gui_dbus_bus_acquired (GDBusConnection *connection,"""
)

print("All GIMP 3.2.8 Android 16 patches applied cleanly.")
PYEOF
