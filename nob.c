/* SPDX-License-Identifier: MIT */
/*
 * RubraSpice build driver. Bootstrap once with `cc nob.c -o nob`; it rebuilds itself after.
 *
 *   ./nob build  [-target linux|windows] [-cc <compiler>]   build libraries, tests, and (on windows) rubraspice.exe
 *   ./nob test   [-target linux|windows] [-cc <compiler>]   build with ASan+UBSan and run tests on Linux; cross-build on Windows
 *   ./nob clean                                             remove build/
 *
 * Output: build/<target>[-san]/ holds libproven.a, libopus.a, libcore.a, rubraspice-tests[.exe],
 * and (on windows) rubraspice.exe. `-target windows` cross-compiles with mingw-w64.
 */
#define NOB_IMPLEMENTATION
#define NOB_STRIP_PREFIX
#include "vendor/proven/nob.h"

#include <string.h>

static const char *proven_dirs[] = {
    "vendor/proven/src/proven", "vendor/proven/platform",
    "vendor/proven/io/src",
    "vendor/proven/fs/src", "vendor/proven/fs/platform",
    "vendor/proven/fmt/src",
    "vendor/proven/float/src",
    "vendor/proven/crypto/src", "vendor/proven/crypto/platform",
    "vendor/proven/codec/src", "vendor/proven/codec/platform",
    "vendor/proven/net/src", "vendor/proven/net/platform",
};

static const char *include_dirs[] = {
    "-Ivendor/proven/include", "-Ivendor/proven/platform",
    "-Ivendor/proven/io/include",
    "-Ivendor/proven/fs/include", "-Ivendor/proven/fs/platform",
    "-Ivendor/proven/fmt/include",
    "-Ivendor/proven/float/include",
    "-Ivendor/proven/crypto/include", "-Ivendor/proven/crypto/platform",
    "-Ivendor/proven/codec/include", "-Ivendor/proven/codec/platform",
    "-Ivendor/proven/net/include", "-Ivendor/proven/net/platform",
    "-Ivendor/slit/src", "-Ivendor/opus/include",
    "-Isrc/core", "-Isrc/codec", "-Isrc/win", "-Isrc/cli",
};

typedef struct {
    const char *name;        /* linux | windows */
    const char *cc;
    const char *ar;
    const char *windres;
    bool windows;
    bool sanitize;
    const char *out;         /* build/<name>[-san] */
} Target;

static const char *opus_dirs[] = { "vendor/opus/src", "vendor/opus/celt", "vendor/opus/silk", "vendor/opus/silk/float" };

/* Third-party code in its own dialect, so without our warnings. */
static void opus_flags(Cmd *cmd, const Target *t) {
    cmd_append(cmd, t->cc, "-std=gnu11", "-w", "-g");
    if (t->sanitize) {
        cmd_append(cmd, "-O1", "-fsanitize=address,undefined",
                   "-fno-omit-frame-pointer", "-fno-sanitize-recover=all");
    } else {
        cmd_append(cmd, "-O2", "-ffunction-sections", "-fdata-sections",
                   "-fstack-protector-strong", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=2");
    }
    cmd_append(cmd, "-DOPUS_BUILD", "-DVAR_ARRAYS", "-DHAVE_LRINTF", "-DHAVE_LRINT", "-DFLOAT_APPROX",
               "-DPACKAGE_VERSION=\"1.6.1\"",
               "-Ivendor/opus/include", "-Ivendor/opus/celt", "-Ivendor/opus/silk", "-Ivendor/opus/silk/float", "-Ivendor/opus");
}

static void common_flags(Cmd *cmd, const Target *t) {
    cmd_append(cmd, t->cc, "-std=c23", "-Wall", "-Wextra", "-Werror", "-g");
    if (t->sanitize) {
        cmd_append(cmd, "-O1", "-fsanitize=address,undefined",
                   "-fno-omit-frame-pointer", "-fno-sanitize-recover=all");
    } else {
        cmd_append(cmd, "-O2", "-fstack-protector-strong", "-U_FORTIFY_SOURCE", "-D_FORTIFY_SOURCE=2");
    }
    if (t->windows) {
        cmd_append(cmd, "-D_WIN32_WINNT=0x0A00", "-DUNICODE", "-D_UNICODE");
    } else {
        cmd_append(cmd, "-D_DEFAULT_SOURCE", "-D_POSIX_C_SOURCE=200809L");
    }
    for (size_t i = 0; i < ARRAY_LEN(include_dirs); ++i) {
        cmd_append(cmd, include_dirs[i]);
    }
}

static bool ends_with(const char *s, const char *suffix) {
    size_t n = strlen(s), m = strlen(suffix);
    return n >= m && strcmp(s + n - m, suffix) == 0;
}

static void headers_of(const char *dir, File_Paths *deps) {
    File_Paths names = { 0 };
    if (!read_entire_dir(dir, &names)) return;
    for (size_t i = 0; i < names.count; ++i) {
        if (ends_with(names.items[i], ".h")) {
            da_append(deps, temp_sprintf("%s/%s", dir, names.items[i]));
        }
    }
}

static bool compile_one(
    const Target *t,
    const char *src,
    const char *obj,
    File_Paths extra_deps) {
    File_Paths deps = { 0 };
    da_append(&deps, src);
    for (size_t k = 0; k < extra_deps.count; ++k) {
        da_append(&deps, extra_deps.items[k]);
    }
    int rebuild = nob_needs_rebuild(obj, deps.items, deps.count);
    if (rebuild < 0) return false;
    if (rebuild == 0) return true;
    Cmd cmd = { 0 };
    common_flags(&cmd, t);
    cmd_append(&cmd, "-c", src, "-o", obj);
    return cmd_run(&cmd);
}

static bool compile_dirs(
    const Target *t,
    const char **dirs,
    size_t n,
    const char *objdir,
    File_Paths extra_deps,
    File_Paths *objs) {
    if (!mkdir_if_not_exists(objdir)) return false;
    Procs procs = { 0 };
    Cmd cmd = { 0 };
    for (size_t d = 0; d < n; ++d) {
        File_Paths names = { 0 };
        if (!read_entire_dir(dirs[d], &names)) return false;
        for (size_t i = 0; i < names.count; ++i) {
            if (!ends_with(names.items[i], ".c")) continue;
            const char *src = temp_sprintf("%s/%s", dirs[d], names.items[i]);
            char *flat = temp_strdup(dirs[d]);
            for (char *p = flat; *p; ++p) {
                if (*p == '/') *p = '_';
            }
            const char *obj = temp_sprintf("%s/%s_%s.o", objdir, flat, names.items[i]);
            da_append(objs, obj);
            File_Paths deps = { 0 };
            da_append(&deps, src);
            for (size_t k = 0; k < extra_deps.count; ++k) {
                da_append(&deps, extra_deps.items[k]);
            }
            int rebuild = nob_needs_rebuild(obj, deps.items, deps.count);
            if (rebuild < 0) return false;
            if (rebuild == 0) continue;
            if (dirs == opus_dirs) opus_flags(&cmd, t);
            else common_flags(&cmd, t);
            cmd_append(&cmd, "-c", src, "-o", obj);
            if (!cmd_run(&cmd, .async = &procs)) return false;
        }
    }
    return procs_wait(procs);
}

static bool archive(const Target *t, const char *lib, File_Paths objs) {
    if (nob_needs_rebuild(lib, objs.items, objs.count) == 0) return true;
    Cmd cmd = { 0 };
    cmd_append(&cmd, t->ar, "rcs", lib);
    for (size_t i = 0; i < objs.count; ++i) {
        cmd_append(&cmd, objs.items[i]);
    }
    if (file_exists(lib) == 1) delete_file(lib);
    return cmd_run(&cmd);
}

/* rubraspice-cli (plan script-runner). On Windows it links the WIC/Media Foundation decoders of
 * src/win, so those objects have to be built before. */
static bool build_cli(const Target *t, const char *libcore, const char *libproven, const char *libopus) {
    File_Paths deps = { 0 }, objs = { 0 };
    headers_of("src/core", &deps);
    headers_of("src/codec", &deps);
    headers_of("src/cli", &deps);
    if (t->windows) headers_of("src/win", &deps);
    const char *dirs[] = { "src/cli" };
    if (!compile_dirs(t, dirs, 1, temp_sprintf("%s/cli", t->out), deps, &objs)) return false;
    if (t->windows) {
        da_append(&objs, temp_sprintf("%s/win/src_win_win_codec.c.o", t->out));
        da_append(&objs, temp_sprintf("%s/win/src_win_win_d3d11.c.o", t->out));
        const char *res_obj = temp_sprintf("%s/cli/rubraspice-cli_res.o", t->out);
        const char *res_deps[] = {
            "src/cli/rubraspice-cli.rc",
            "src/cli/rubraspice-cli.manifest",
            "src/win/rubraspice.ico",
        };
        int rebuild = nob_needs_rebuild(res_obj, res_deps, ARRAY_LEN(res_deps));
        if (rebuild < 0) return false;
        if (rebuild != 0) {
            Cmd cmd = { 0 };
            cmd_append(&cmd, t->windres, "-I", "src/cli", "-O", "coff", "src/cli/rubraspice-cli.rc", "-o", res_obj);
            if (!cmd_run(&cmd)) return false;
        }
        da_append(&objs, res_obj);
    }
    const char *exe = temp_sprintf("%s/rubraspice-cli%s", t->out, t->windows ? ".exe" : "");
    File_Paths link_deps = { 0 };
    for (size_t i = 0; i < objs.count; ++i) da_append(&link_deps, objs.items[i]);
    da_append(&link_deps, libcore);
    da_append(&link_deps, libproven);
    da_append(&link_deps, libopus);
    if (nob_needs_rebuild(exe, link_deps.items, link_deps.count) == 0) return true;
    Cmd cmd = { 0 };
    cmd_append(&cmd, t->cc, "-g");
    if (t->sanitize) cmd_append(&cmd, "-fsanitize=address,undefined");
    if (t->windows) cmd_append(&cmd, "-mconsole", "-static");
    cmd_append(&cmd, "-o", exe);
    for (size_t i = 0; i < objs.count; ++i) cmd_append(&cmd, objs.items[i]);
    cmd_append(&cmd, libcore, libproven, libopus);
    if (t->windows) {
        cmd_append(&cmd, "-lole32", "-lwindowscodecs", "-luuid", "-lmfuuid",
                   "-lwinpthread", "-lbcrypt", "-lws2_32", "-lcrypt32");
    } else {
        cmd_append(&cmd, "-pthread", "-ldl", "-lm");
    }
    return cmd_run(&cmd);
}

static bool build(const Target *t, const char **test_exe_out) {
    if (!mkdir_if_not_exists("build") || !mkdir_if_not_exists(t->out)) return false;

    File_Paths proven_objs = { 0 }, no_deps = { 0 };
    if (!compile_dirs(t, proven_dirs, ARRAY_LEN(proven_dirs),
                      temp_sprintf("%s/proven", t->out), no_deps, &proven_objs)) {
        return false;
    }
    const char *libproven = temp_sprintf("%s/libproven.a", t->out);
    if (!archive(t, libproven, proven_objs)) return false;

    File_Paths opus_objs = { 0 };
    if (!compile_dirs(t, opus_dirs, ARRAY_LEN(opus_dirs), temp_sprintf("%s/opus", t->out), no_deps, &opus_objs)) return false;
    const char *libopus = temp_sprintf("%s/libopus.a", t->out);
    if (!archive(t, libopus, opus_objs)) return false;

    File_Paths core_deps = { 0 }, core_objs = { 0 };
    headers_of("src/core", &core_deps);
    headers_of("src/codec", &core_deps);
    const char *core_dirs[] = { "src/core", "src/codec" };
    if (!compile_dirs(t, core_dirs, ARRAY_LEN(core_dirs),
                      temp_sprintf("%s/core", t->out), core_deps, &core_objs)) {
        return false;
    }
    const char *libcore = temp_sprintf("%s/libcore.a", t->out);
    if (!archive(t, libcore, core_objs)) return false;

    File_Paths test_deps = { 0 }, test_objs = { 0 };
    headers_of("src/core", &test_deps);
    headers_of("src/codec", &test_deps);
    headers_of("tests", &test_deps);
    if (!t->windows) headers_of("src/cli", &test_deps);
    const char *test_dirs[] = { "tests" };
    if (!compile_dirs(t, test_dirs, 1,
                      temp_sprintf("%s/tests", t->out), test_deps, &test_objs)) {
        return false;
    }
    if (!t->windows) {   /* the runner's session, against a mock server (test_ws.c), and its recording (test_rec.c) */
        const char *names[] = { "rs_cli_sess", "rs_cli_rec", "rs_cli_enc_posix", "rs_cli_file", "rs_cli_mcp" };
        for (size_t i = 0; i < ARRAY_LEN(names); ++i) {
            const char *obj = temp_sprintf("%s/tests/%s.c.o", t->out, names[i]);
            if (!compile_one(t, temp_sprintf("src/cli/%s.c", names[i]), obj, test_deps)) return false;
            da_append(&test_objs, obj);
        }
    }
    if (t->windows) {
        da_append(&test_deps, "src/win/win_codec.h");
        da_append(&test_deps, "src/win/win_d3d11.h");
        da_append(&test_deps, "src/win/win_sasl.h");
        const char *win_codec_obj = temp_sprintf("%s/tests/win_codec.c.o", t->out);
        if (!compile_one(t, "src/win/win_codec.c", win_codec_obj, test_deps)) {
            return false;
        }
        da_append(&test_objs, win_codec_obj);
        const char *win_d3d11_obj = temp_sprintf("%s/tests/win_d3d11.c.o", t->out);
        if (!compile_one(t, "src/win/win_d3d11.c", win_d3d11_obj, test_deps)) {
            return false;
        }
        da_append(&test_objs, win_d3d11_obj);
        const char *win_sasl_obj = temp_sprintf("%s/tests/win_sasl.c.o", t->out);
        if (!compile_one(t, "src/win/win_sasl.c", win_sasl_obj, test_deps)) {
            return false;
        }
        da_append(&test_objs, win_sasl_obj);
    }

    const char *test_exe = temp_sprintf("%s/rubraspice-tests%s", t->out, t->windows ? ".exe" : "");
    File_Paths test_link_deps = { 0 };
    for (size_t i = 0; i < test_objs.count; ++i) {
        da_append(&test_link_deps, test_objs.items[i]);
    }
    da_append(&test_link_deps, libcore);
    da_append(&test_link_deps, libproven);
    da_append(&test_link_deps, libopus);
    if (nob_needs_rebuild(test_exe, test_link_deps.items, test_link_deps.count) != 0) {
        Cmd cmd = { 0 };
        cmd_append(&cmd, t->cc, "-g");
        if (t->sanitize) cmd_append(&cmd, "-fsanitize=address,undefined");
        cmd_append(&cmd, "-o", test_exe);
        for (size_t i = 0; i < test_objs.count; ++i) cmd_append(&cmd, test_objs.items[i]);
        cmd_append(&cmd, libcore, libproven, libopus);
        if (t->windows) {
            cmd_append(&cmd, "-static", "-lole32", "-lwindowscodecs", "-luuid", "-lmfuuid",
                       "-lwinpthread", "-lbcrypt", "-lws2_32", "-lcrypt32");
        } else {
            cmd_append(&cmd, "-pthread", "-ldl", "-lm");
        }
        if (!cmd_run(&cmd)) return false;
    }
    if (test_exe_out) *test_exe_out = test_exe;

    if (!t->windows && !build_cli(t, libcore, libproven, libopus)) return false;

    if (t->windows) {
        File_Paths slit_deps = { 0 }, slit_objs = { 0 };
        da_append(&slit_deps, "vendor/slit/src/slit_gui.h");
        headers_of("vendor/slit/src/core", &slit_deps);
        const char *slit_dirs[] = { "vendor/slit/src/core", "vendor/slit/src/mod" };
        if (!compile_dirs(t, slit_dirs, 2,
                          temp_sprintf("%s/slit", t->out), slit_deps, &slit_objs)) {
            return false;
        }
        const char *libslit = temp_sprintf("%s/libslit.a", t->out);
        if (!archive(t, libslit, slit_objs)) return false;

        File_Paths win_deps = { 0 }, win_objs = { 0 };
        headers_of("src/core", &win_deps);
        headers_of("src/codec", &win_deps);
        headers_of("src/win", &win_deps);
        da_append(&win_deps, "vendor/slit/src/slit_gui.h");
        const char *win_dirs[] = { "src/win" };
        if (!compile_dirs(t, win_dirs, 1,
                          temp_sprintf("%s/win", t->out), win_deps, &win_objs)) {
            return false;
        }
        const char *res_obj = temp_sprintf("%s/win/rubraspice_res.o", t->out);
        const char *res_deps[] = {
            "src/win/rubraspice.rc",
            "src/win/rubraspice.ico",
            "src/win/rubraspice.manifest",
        };
        int res_rebuild = nob_needs_rebuild(res_obj, res_deps, ARRAY_LEN(res_deps));
        if (res_rebuild < 0) return false;
        if (res_rebuild != 0) {
            Cmd cmd = { 0 };
            cmd_append(&cmd, t->windres, "-I", "src/win", "-O", "coff",
                       "src/win/rubraspice.rc", "-o", res_obj);
            if (!cmd_run(&cmd)) return false;
        }
        const char *app_exe = temp_sprintf("%s/rubraspice.exe", t->out);
        File_Paths app_link_deps = { 0 };
        for (size_t i = 0; i < win_objs.count; ++i) {
            da_append(&app_link_deps, win_objs.items[i]);
        }
        da_append(&app_link_deps, res_obj);
        da_append(&app_link_deps, libslit);
        da_append(&app_link_deps, libcore);
        da_append(&app_link_deps, libproven);
        da_append(&app_link_deps, libopus);
        if (nob_needs_rebuild(app_exe, app_link_deps.items, app_link_deps.count) != 0) {
            Cmd cmd = { 0 };
            cmd_append(&cmd, t->cc, "-g", "-mwindows", "-municode", "-static", "-o", app_exe);
            for (size_t i = 0; i < win_objs.count; ++i) cmd_append(&cmd, win_objs.items[i]);
            cmd_append(&cmd, res_obj, libslit, libcore, libproven, libopus);
            cmd_append(&cmd, "-lgdi32", "-luser32", "-ladvapi32", "-lcomctl32", "-lcomdlg32", "-lshell32",
                       "-lole32", "-lwindowscodecs", "-luuid", "-lmfuuid",
                       "-lwinpthread", "-lbcrypt", "-lws2_32", "-lcrypt32");
            if (!cmd_run(&cmd)) return false;
        }
        if (!build_cli(t, libcore, libproven, libopus)) return false;
    }

    return true;
}

static int usage(void) {
    fprintf(stderr, "usage: ./nob build|test|clean [-target linux|windows] [-cc <compiler>]\n");
    return 1;
}

int main(int argc, char **argv) {
    GO_REBUILD_URSELF(argc, argv);

    shift(argv, argc);
    if (argc == 0) return usage();
    const char *command = shift(argv, argc);

    Target t = { .name = "linux", .cc = "cc", .ar = "ar" };
    const char *cc = NULL;
    while (argc > 0) {
        const char *a = shift(argv, argc);
        if (strcmp(a, "-target") == 0 && argc > 0) {
            t.name = shift(argv, argc);
        } else if (strcmp(a, "-cc") == 0 && argc > 0) {
            cc = shift(argv, argc);
        } else {
            return usage();
        }
    }

    if (strcmp(t.name, "windows") == 0) {
        t.windows = true;
        t.cc = "x86_64-w64-mingw32-gcc";
        t.ar = "x86_64-w64-mingw32-ar";
        const char *wr = getenv("RUBRASPICE_WINDRES");
        t.windres = (wr != NULL && wr[0] != '\0') ? wr : "x86_64-w64-mingw32-windres";
    } else if (strcmp(t.name, "linux") != 0) {
        return usage();
    }
    if (cc) t.cc = cc;

    if (strcmp(command, "clean") == 0) {
        Cmd cmd = { 0 };
        cmd_append(&cmd, "rm", "-rf", "build");
        return cmd_run(&cmd) ? 0 : 1;
    }
    if (strcmp(command, "build") == 0) {
        t.out = temp_sprintf("build/%s", t.name);
        return build(&t, NULL) ? 0 : 1;
    }
    if (strcmp(command, "test") == 0) {
        if (t.windows) {
            t.out = temp_sprintf("build/%s", t.name);
            const char *test_exe = NULL;
            if (!build(&t, &test_exe)) return 1;
            nob_log(INFO, "built %s: run it on Windows; a cross-build is not a Windows result", test_exe);
            return 0;
        }
        t.sanitize = true;
        t.out = temp_sprintf("build/%s-san", t.name);
        const char *test_exe = NULL;
        if (!build(&t, &test_exe)) return 1;
        Cmd cmd = { 0 };
        cmd_append(&cmd, test_exe);
        return cmd_run(&cmd) ? 0 : 1;
    }
    return usage();
}
