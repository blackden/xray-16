# L0 `core`: UTF-8 / CP1251 conversion (ported legacy tests) and #24 hardening.
xr_add_l0_test(core_cp1251_codepoint SOURCES cp1251_codepoint_test.cpp LIBS xrCore LABELS core ICONV)
xr_add_l0_test(core_cp1251_roundtrip SOURCES cp1251_roundtrip_test.cpp LIBS xrCore LABELS core ICONV)
xr_add_l0_test(core_mb_decode        SOURCES mb_decode_test.cpp        LIBS xrCore LABELS core)
xr_add_l0_test(core_safe_append      SOURCES safe_append_test.cpp      LIBS xrCore LABELS core ICONV)
xr_add_l0_test(core_utf8_boundary    SOURCES utf8_boundary_test.cpp    LIBS xrCore LABELS core)
xr_add_l0_test(core_utf8_decode      SOURCES utf8_decode_test.cpp      LIBS xrCore LABELS core)
xr_add_l0_test(core_utf8_validator   SOURCES utf8_validator_test.cpp   LIBS xrCore LABELS core)
xr_add_l0_test(core_hardening        SOURCES core_hardening_test.cpp   LIBS xrCore LABELS core)
