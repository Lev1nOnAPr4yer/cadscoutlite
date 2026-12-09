# Like vcpkg's x64-windows (DLLs, as the Qt and OpenCASCADE licences require), but the libraries are only built in Release:
# the GitHub build only makes the Release program, so this halves the time spent building Qt and OpenCASCADE.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_BUILD_TYPE release)
