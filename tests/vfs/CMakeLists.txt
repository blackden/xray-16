# L0 `vfs`: GameDataResolver, cfg_save helpers (#47), CInifile, CLocatorAPI archives + -overlaypath (#24).
xr_add_l0_test(vfs_hardening    SOURCES vfs_hardening_test.cpp LIBS xrVfs xrCore xrMiscMath LABELS vfs)
xr_add_l0_test(vfs_encoding     SOURCES vfs_encoding_test.cpp  LIBS xrVfs xrCore xrMiscMath LABELS vfs)
xr_add_l0_test(vfs_xml_encoding_test SOURCES xml_encoding_test.cpp LIBS xrVfs xrCore xrMiscMath LABELS vfs)
