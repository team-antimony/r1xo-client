/* Standalone unit & integration test runner for fastdl.c (-DFASTDL_STANDALONE). */
#define FASTDL_STANDALONE
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "component/fastdl.h"

static void run_unit_tests(void)
{
    fastdl_entry_t entries[16];
    int n;

    /* URL validation */
    assert(fastdl_valid_url("http://127.0.0.1:8080"));
    assert(fastdl_valid_url("https://dl.example.com/r1xo"));
    assert(!fastdl_valid_url("file:///C:/Windows/win.ini"));
    assert(!fastdl_valid_url("ftp://example.com/mod.ff"));
    assert(!fastdl_valid_url("\\\\server\\share"));
    assert(!fastdl_valid_url("http://example.com/a b"));
    assert(!fastdl_valid_url("http://example.com/a;b"));
    assert(!fastdl_valid_url(""));

    /* Package name validation */
    assert(fastdl_valid_pkg_name("test_mod-1.0"));
    assert(!fastdl_valid_pkg_name(".."));
    assert(!fastdl_valid_pkg_name("a/../b"));
    assert(!fastdl_valid_pkg_name("a/b"));
    assert(!fastdl_valid_pkg_name(""));

    /* Relative path & extension allowlist */
    assert(fastdl_valid_rel_path("mod.ff"));
    assert(fastdl_valid_rel_path("zone/mod.ff"));
    assert(fastdl_valid_rel_path("images/camo_gold.iwi"));
    assert(fastdl_valid_rel_path("models/weapon_custom_lod0"));
    assert(fastdl_valid_rel_path("sound/shot.wav"));
    assert(fastdl_valid_rel_path("config/mod.cfg"));
    assert(!fastdl_valid_rel_path("payload.dll"));
    assert(!fastdl_valid_rel_path("dropper.exe"));
    assert(!fastdl_valid_rel_path("run.bat"));
    assert(!fastdl_valid_rel_path("run.cmd"));
    assert(!fastdl_valid_rel_path("run.ps1"));
    assert(!fastdl_valid_rel_path("../escape.ff"));
    assert(!fastdl_valid_rel_path("images/../../escape.iwi"));
    assert(!fastdl_valid_rel_path("/abs/mod.ff"));
    assert(!fastdl_valid_rel_path("C:/mod.ff"));
    assert(!fastdl_valid_rel_path("manifest.json"));
    assert(!fastdl_valid_rel_path("models/nested/bad"));

    /* FastFile magic */
    assert(fastdl_check_ff_magic((const unsigned char *)"IWff0100xxxx", 12));
    assert(fastdl_check_ff_magic((const unsigned char *)"IWffu100xxxx", 12));
    assert(!fastdl_check_ff_magic((const unsigned char *)"MZ\x90\x00\x03\x00\x00\x00", 8));
    assert(!fastdl_check_ff_magic((const unsigned char *)"IWff", 4));

    /* Manifest parser: valid */
    n = fastdl_parse_manifest(
        "{\"version\":1,\"kind\":\"mod\",\"name\":\"demo\",\"files\":["
        "{\"path\":\"mod.ff\",\"size\":1024,\"sha256\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"},"
        "{\"path\":\"models/custom_lod0\",\"size\":2048,\"sha256\":\"abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789\"}"
        "]}", entries, 16, 10ULL << 20);
    assert(n == 2);
    assert(strcmp(entries[0].path, "mod.ff") == 0 && entries[0].size == 1024);
    assert(strcmp(entries[1].path, "models/custom_lod0") == 0 && entries[1].size == 2048);

    /* Manifest parser: reject disallowed extension, traversal, oversize, bad sha */
    assert(fastdl_parse_manifest("{\"files\":[{\"path\":\"evil.dll\",\"size\":10,\"sha256\":\"\"}]}", entries, 16, 1024) == -1);
    assert(fastdl_parse_manifest("{\"files\":[{\"path\":\"../evil.ff\",\"size\":10,\"sha256\":\"\"}]}", entries, 16, 1024) == -1);
    assert(fastdl_parse_manifest("{\"files\":[{\"path\":\"mod.ff\",\"size\":2048,\"sha256\":\"\"}]}", entries, 16, 1024) == -1);
    assert(fastdl_parse_manifest("{\"files\":[{\"path\":\"mod.ff\",\"size\":10,\"sha256\":\"not-hex\"}]}", entries, 16, 1024) == -1);

    puts("fastdl unit tests: PASS");
}

int main(int argc, char **argv)
{
    run_unit_tests();

    /* Optional live HTTP integration mode: test_fastdl.exe <base_url> <dest_mods_dir> <dest_usermaps_dir> */
    if (argc >= 4) {
        const char *url = argv[1];
        const char *mods_dir = argv[2];
        const char *um_dir = argv[3];
        char err[160];
        volatile LONG cancel = 0;

        /* 1. Full manifest sync of mods/test_fastdl (mod.ff + images/test.iwi + models/test_model0) */
        assert(fastdl_sync_package(url, 0, "test_fastdl", mods_dir, 10ULL << 20, 50ULL << 20,
                                   &cancel, NULL, NULL, "test-server", err, sizeof(err)) == 1);

        /* 2. Incremental re-sync must succeed and skip matching SHA-256 files */
        assert(fastdl_sync_package(url, 0, "test_fastdl", mods_dir, 10ULL << 20, 50ULL << 20,
                                   &cancel, NULL, NULL, "test-server", err, sizeof(err)) == 1);

        /* 3. Tampered SHA-256 package must fail cleanly */
        assert(fastdl_sync_package(url, 0, "test_tampered", mods_dir, 10ULL << 20, 50ULL << 20,
                                   &cancel, NULL, NULL, "test-server", err, sizeof(err)) == 0);
        printf("  tampered rejected cleanly: %s\n", err);

        /* 4. Bad .ff magic must fail cleanly */
        assert(fastdl_sync_package(url, 0, "test_badmagic", mods_dir, 10ULL << 20, 50ULL << 20,
                                   &cancel, NULL, NULL, "test-server", err, sizeof(err)) == 0);
        printf("  bad magic rejected cleanly: %s\n", err);

        /* 5. Oversize file cap must fail cleanly */
        assert(fastdl_sync_package(url, 0, "test_fastdl", mods_dir, 8, 50ULL << 20,
                                   &cancel, NULL, NULL, "test-server", err, sizeof(err)) == 0);
        printf("  oversize rejected cleanly: %s\n", err);

        /* 6. Cancelled download must abort cleanly */
        cancel = 1;
        assert(fastdl_sync_package(url, 0, "test_fastdl", mods_dir, 10ULL << 20, 50ULL << 20,
                                   &cancel, NULL, NULL, "test-server", err, sizeof(err)) == 0);
        cancel = 0;

        /* 7. Single-file 404 fallback for usermap without manifest.json */
        assert(fastdl_sync_package(url, 1, "mp_testum", um_dir, 10ULL << 20, 50ULL << 20,
                                   &cancel, NULL, NULL, "test-server", err, sizeof(err)) == 1);

        puts("fastdl live HTTP integration tests: PASS");
    }
    return 0;
}
