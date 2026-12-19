cmake_minimum_required(VERSION 3.16)
project(XrdOssMdsplus VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 14)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# The three plugins are independently buildable, because their dependencies do
# not overlap and the conda packages built from them are separate: the client
# transport needs MDSplus and curl but no XRootD, and the relay needs XRootD but
# -- as its whole design point -- no MDSplus at all. Building one must therefore
# not require the other's dependencies to be installed.
option(BUILD_CLIENT "Build the MDSplus fdp:// transport (libMdsIpFDP.so)" ON)
option(BUILD_RELAY  "Build the mdsip relay (libXrdHttpMdsip-5.so)" ON)
option(BUILD_OSS    "Build the virtual-file plugin (libXrdOssMdsplus-5.so)" ON)
option(BUILD_PELICAN "Build the MDSplus pelican:// thick-client transport (libMdsIpPELICAN.so)" ON)
option(BUILD_TESTS  "Build tests" ON)

# Tests span all three, so they pull in every dependency regardless of which
# plugins are selected. A packaging build turns them off.
if(BUILD_OSS OR BUILD_RELAY OR BUILD_TESTS)
    set(NEED_XROOTD ON)
endif()
if(BUILD_OSS OR BUILD_CLIENT OR BUILD_PELICAN OR BUILD_TESTS)
    set(NEED_MDSPLUS ON)
endif()
if(BUILD_CLIENT OR BUILD_PELICAN OR BUILD_TESTS)
    set(NEED_CURL ON)
endif()

if(NEED_XROOTD)
    # Conda does not ship .pc files for XRootD, so find it by hand.
    find_path(XROOTD_INCLUDE_DIR
        NAMES XrdOss/XrdOssWrapper.hh
        HINTS ${CMAKE_PREFIX_PATH}/include/xrootd $ENV{PREFIX}/include/xrootd $ENV{CONDA_PREFIX}/include/xrootd
    )
    find_path(XROOTD_LIB_DIR
        NAMES libXrdUtils.so
        HINTS ${CMAKE_PREFIX_PATH}/lib $ENV{PREFIX}/lib $ENV{CONDA_PREFIX}/lib
    )
    if(NOT XROOTD_INCLUDE_DIR)
        message(FATAL_ERROR "XRootD headers not found (looking for XrdOss/XrdOssWrapper.hh)")
    endif()
    if(NOT XROOTD_LIB_DIR)
        message(FATAL_ERROR "XRootD libraries not found")
    endif()
    message(STATUS "XRootD includes: ${XROOTD_INCLUDE_DIR}")
    message(STATUS "XRootD libs:     ${XROOTD_LIB_DIR}")
endif()

# MDSplus: only MdsIpShr, the mdsip protocol client. No object model, no
# treeshr -- nothing that opens files or evaluates TDI in this process.
# Headers are vendored: the MDSplus binary RPMs ship none. See
# third_party/mdsplus/README.md.
set(MDSPLUS_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mdsplus)
if(NEED_MDSPLUS)
    find_path(MDSPLUS_LIB_DIR NAMES libMdsIpShr${CMAKE_SHARED_LIBRARY_SUFFIX}
        HINTS ${CMAKE_PREFIX_PATH}/lib $ENV{PREFIX}/lib $ENV{CONDA_PREFIX}/lib)
    if(NOT MDSPLUS_LIB_DIR)
        message(FATAL_ERROR "libMdsIpShr${CMAKE_SHARED_LIBRARY_SUFFIX} not found")
    endif()
    message(STATUS "MDSplus includes: ${MDSPLUS_INCLUDE_DIR}")
    message(STATUS "MDSplus libs:     ${MDSPLUS_LIB_DIR}")
endif()

# XrdHttpExtHandler.hh ships in neither xrootd-devel nor conda-forge's xrootd;
# it exists only in the XRootD source tree. See third_party/xrootd/README.md.
set(XROOTD_VENDORED_INCLUDE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/third_party/xrootd)
if(BUILD_RELAY)
    find_library(XROOTD_HTTPUTILS_LIB NAMES XrdHttpUtils HINTS ${XROOTD_LIB_DIR})
    if(NOT XROOTD_HTTPUTILS_LIB)
        message(FATAL_ERROR "libXrdHttpUtils.so not found; it implements XrdHttpExtReq")
    endif()
endif()

if(NEED_CURL)
    find_package(CURL REQUIRED)
endif()

option(BUILD_POINT "Build the HTTP point endpoint (needs libptd3d)" OFF)

# libptd3d, for the HTTP point endpoint. Built PTDATA_WITH_FDPIO=OFF and
# PTDATA_WITH_HTTP=OFF so the library is physically incapable of remote I/O:
# the origin reads local files, and a library that cannot reach the network
# cannot be turned into an egress path.
#
# Optional on purpose. The relay predates this and must keep building where
# libptd3d is not installed; the point endpoint simply is not built there.
set(PTDATA_ROOT "" CACHE PATH "libptd3d install prefix")
find_path(PTDATA_INCLUDE_DIR NAMES ptdata/shot_locator.h
    HINTS ${PTDATA_ROOT}/include/ptd3d $ENV{PTDATA_ROOT}/include/ptd3d
          ${CMAKE_PREFIX_PATH}/include/ptd3d)
# Prefer the static archive. The deployed plugin is compiled inside the Pelican
# origin image and bind-mounted in, and it must be self-contained: a runtime
# dependency on libptd3d.so would have to be mounted beside it and kept
# version-matched. This is the same reason the MDSplus static archives are
# linked in above. A shared library is accepted so a development tree without
# -DPTDATA_BUILD_STATIC=ON still builds; the packaging assertion is what
# enforces static for anything shipped.
find_library(PTDATA_LIBRARY NAMES libptd3d.a ptd3d
    HINTS ${PTDATA_ROOT}/lib ${PTDATA_ROOT}/lib64 $ENV{PTDATA_ROOT}/lib
          ${CMAKE_PREFIX_PATH}/lib)

if(NOT BUILD_POINT)
    # Opt-in, not auto-detected, because getting this wrong produces a plugin
    # that builds and tests clean and then cannot be loaded at all.
    # libptd3d is C++20; compiled by the conda toolchain it requires
    # GLIBCXX_3.4.31, while the AlmaLinux 9 origin image tops out below 3.4.30.
    # Measured: the relay alone needs 3.4.21, and linking conda-built ptd3d
    # raises it to 3.4.31. So the point endpoint must be compiled in-image
    # (Containerfile.build), and a conda build must not quietly acquire it just
    # because ptdata happens to be installed.
    set(HAVE_PTDATA FALSE)
elseif(PTDATA_INCLUDE_DIR AND PTDATA_LIBRARY)
    set(HAVE_PTDATA TRUE)
    message(STATUS "Found libptd3d: ${PTDATA_LIBRARY}")
    if(PTDATA_LIBRARY MATCHES "\\.a$")
        message(STATUS "  static archive: the plugin will be self-contained")
    else()
        message(WARNING
            "libptd3d is a shared library, so the plugin will carry a runtime "
            "dependency on it. Fine for development; build ptdata with "
            "-DPTDATA_BUILD_STATIC=ON for anything deployed.")
    endif()
    add_library(pointcore OBJECT src/ArchiveIo.cc src/PointStore.cc)
    target_include_directories(pointcore PRIVATE src ${PTDATA_INCLUDE_DIR})
    # ptdata's headers need C++20 (std::span, std::optional). Raised only on
    # these targets: the rest of the repo is C++14 for XRootD and MDSplus, and
    # PointStore.hh deliberately exposes no ptdata type so nothing else has to
    # move.
    target_compile_features(pointcore PUBLIC cxx_std_20)
else()
    message(FATAL_ERROR
        "BUILD_POINT=ON but libptd3d was not found. Point -DPTDATA_ROOT at an "
        "install built with -DPTDATA_BUILD_STATIC=ON -DPTDATA_WITH_FDPIO=OFF "
        "-DPTDATA_WITH_HTTP=OFF, or leave BUILD_POINT off.")
endif()

if(BUILD_OSS OR BUILD_TESTS)
    add_library(core OBJECT
        src/Base64Url.cc
        src/TdiPath.cc
        src/TreeVersion.cc
        src/MdsIpClient.cc
        src/ResultCache.cc
    )
    target_include_directories(core PUBLIC src ${XROOTD_INCLUDE_DIR} ${MDSPLUS_INCLUDE_DIR})
endif()

# The relay shares nothing with `core`: it links no MDSplus library at all,
# speaking mdsip over a plain socket rather than through libMdsIpShr.
if(BUILD_RELAY OR BUILD_TESTS)
    add_library(relaycore OBJECT src/MdsipSession.cc)
    target_include_directories(relaycore PUBLIC src)
endif()

# Client transport: the tunnel's other half.
if(BUILD_CLIENT)
    add_library(clientcore OBJECT src/MdsipCall.cc src/HttpTunnel.cc)
    target_include_directories(clientcore PUBLIC src ${MDSPLUS_INCLUDE_DIR})
    target_link_libraries(clientcore PUBLIC CURL::libcurl)
endif()

if(BUILD_OSS)
    add_library(XrdOssMdsplus MODULE
        src/OssMdsplus.cc
        $<TARGET_OBJECTS:core>
    )
    target_include_directories(XrdOssMdsplus PRIVATE src ${XROOTD_INCLUDE_DIR})
    target_link_directories(XrdOssMdsplus PRIVATE ${XROOTD_LIB_DIR})
    target_link_directories(XrdOssMdsplus PRIVATE ${MDSPLUS_LIB_DIR})
    target_link_libraries(XrdOssMdsplus XrdUtils MdsIpShr)

    # XRootD appends the plugin version to an osslib name itself, so the file on
    # disk must carry -5 while configs reference the UNSUFFIXED name. Referencing
    # "...-5.so" makes XRootD look for "...-5-5.so" and only reach the right file
    # via a fallback (observed in Task 0).
    set_target_properties(XrdOssMdsplus PROPERTIES PREFIX "lib" OUTPUT_NAME "XrdOssMdsplus-5")
    list(APPEND INSTALL_TARGETS XrdOssMdsplus)
endif()

# The mdsip-over-HTTPS relay: an XrdHttpExtHandler on the origin's own port.
if(BUILD_RELAY)
    if(HAVE_PTDATA)
        # The point endpoint rides the existing handler: XRootD allows four
        # HTTP ext handlers (MAX_XRDHTTPEXTHANDLERS) and Pelican plus this
        # relay already use all four, so a fifth would be a startup abort.
        set(POINT_OBJECTS $<TARGET_OBJECTS:pointcore>)
    else()
        set(POINT_OBJECTS "")
    endif()

    add_library(XrdHttpMdsip MODULE
        src/HttpRelay.cc
        $<TARGET_OBJECTS:relaycore>
        ${POINT_OBJECTS}
    )
    target_include_directories(XrdHttpMdsip PRIVATE src ${XROOTD_INCLUDE_DIR}
                               ${XROOTD_VENDORED_INCLUDE_DIR})
    target_link_directories(XrdHttpMdsip PRIVATE ${XROOTD_LIB_DIR})
    target_link_libraries(XrdHttpMdsip XrdUtils ${XROOTD_HTTPUTILS_LIB} pthread)
    if(HAVE_PTDATA)
        # HttpRelay.cc stays at the repo's C++14: PointStore.hh is a PIMPL and
        # exposes no ptdata type, so only pointcore needs C++20.
        target_link_libraries(XrdHttpMdsip ${PTDATA_LIBRARY})
    endif()
    # Same -5 suffix rule as the osslib above: XrdOucPinLoader appends the plugin
    # version, so configs must reference the UNSUFFIXED name.
    set_target_properties(XrdHttpMdsip PROPERTIES PREFIX "lib" OUTPUT_NAME "XrdHttpMdsip-5")
    list(APPEND INSTALL_TARGETS XrdHttpMdsip)
endif()

# The MDSplus thin-client transport. MDSplus's LoadIo() builds the image name
# "MdsIp" + uppercased scheme and resolves the symbol Io, so scheme fdp:// means
# this file must be named libMdsIpFDP.so EXACTLY -- no version suffix. That is
# the opposite of the XRootD plugins above, where XrdOucPinLoader appends one.
if(BUILD_CLIENT)
    add_library(MdsIpFDP MODULE
        src/MdsIpFDP.cc
        $<TARGET_OBJECTS:clientcore>
    )
    target_include_directories(MdsIpFDP PRIVATE src ${MDSPLUS_INCLUDE_DIR})
    target_link_directories(MdsIpFDP PRIVATE ${MDSPLUS_LIB_DIR})
    # MdsIpShr provides ConnectionSetInfo/ConnectionGetInfo. It is always already
    # loaded in the process -- LoadIo() lives in it -- but linking makes the
    # dependency explicit rather than relying on the loader's global scope.
    target_link_libraries(MdsIpFDP CURL::libcurl MdsIpShr)
    set_target_properties(MdsIpFDP PROPERTIES PREFIX "lib" OUTPUT_NAME "MdsIpFDP")
    # MDSplus appends its shared-library suffix, .dylib on macOS, where CMake
    # would give a MODULE .so.
    if(APPLE)
        set_target_properties(MdsIpFDP PROPERTIES SUFFIX ".dylib")
    endif()
    list(APPEND INSTALL_TARGETS MdsIpFDP)
endif()

# The pelican:// thick-client transport. Same naming rule as libMdsIpFDP.so:
# LoadIo() builds "MdsIp" + uppercased scheme, so the file must be named
# libMdsIpPELICAN.so exactly. It answers MDSplus's file-I/O messages itself,
# from Pelican over HTTPS; nothing in it evaluates TDI.
if(BUILD_PELICAN)
    add_library(MdsIpPELICAN MODULE
        src/MdsIpPelican.cc
        src/MdsipCall.cc
        src/HttpTunnel.cc
        src/PelicanPath.cc
        src/MdsioServer.cc
        src/PelicanSource.cc
    )
    target_include_directories(MdsIpPELICAN PRIVATE src ${MDSPLUS_INCLUDE_DIR})
    target_link_directories(MdsIpPELICAN PRIVATE ${MDSPLUS_LIB_DIR})
    target_link_libraries(MdsIpPELICAN CURL::libcurl MdsIpShr)
    set_target_properties(MdsIpPELICAN PROPERTIES PREFIX "lib" OUTPUT_NAME "MdsIpPELICAN")
    # Only Io() (explicit default visibility) is exported.
    set_target_properties(MdsIpPELICAN PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    if(APPLE)
        set_target_properties(MdsIpPELICAN PROPERTIES SUFFIX ".dylib")
    endif()
    list(APPEND INSTALL_TARGETS MdsIpPELICAN)
endif()

include(GNUInstallDirs)
if(INSTALL_TARGETS)
    install(TARGETS ${INSTALL_TARGETS} LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()

# The modern PTDATA2/PTHEAD2/PTHEAD2_ASCII, shipped with the CLIENT package.
# They are MDSplus-side TDI, so they belong with mdsip-fdp; the relay links no
# MDSplus at all and has no use for them.
#
# Installed to share/fdp/tdi rather than under <prefix>/tdi DELIBERATELY.
# MDS_PATH entries are searched in order AND recursively, so putting these
# under a directory a consumer already has on MDS_PATH would make resolution
# depend on which of two same-named .fun files the recursive walk reaches
# first. Measured 2026-08-17: with both a fdp/ and a d3d/ptdata2/ copy under
# one entry, ours won -- but that is unspecified behaviour, not a guarantee,
# and if it ever flipped the caller would silently get the SITE version, which
# is the one with the `missing || operators` bug. Install outside, and make the
# consumer name this directory explicitly and ahead of the site library:
#
#     MDS_PATH="$CONDA_PREFIX/share/fdp/tdi;$CONDA_PREFIX/tdi"
#
# Explicit and ordered beats lucky.
if(BUILD_CLIENT)
    file(GLOB FDP_TDI_FUNS "${CMAKE_CURRENT_SOURCE_DIR}/tdi/fdp/*.fun")
    if(NOT FDP_TDI_FUNS)
        message(FATAL_ERROR
            "tdi/fdp/*.fun not found -- the client package would install no TDI "
            "functions and PTDATA2 would resolve to the site version.")
    endif()
    install(FILES ${FDP_TDI_FUNS}
            DESTINATION ${CMAKE_INSTALL_DATADIR}/fdp/tdi)
endif()

# The pelicanthin:// thin client: MDSplus runs mdsip-client-<scheme> from PATH
# for a scheme with no libMdsIp<SCHEME>, so the helper ships in bin/.
if(BUILD_PELICAN)
    install(PROGRAMS scripts/mdsip-client-pelicanthin
            DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()

if(BUILD_TESTS)
    enable_testing()
    find_path(DOCTEST_INCLUDE_DIR NAMES doctest/doctest.h
        HINTS ${CMAKE_PREFIX_PATH}/include $ENV{PREFIX}/include $ENV{CONDA_PREFIX}/include)
    if(NOT DOCTEST_INCLUDE_DIR)
        message(FATAL_ERROR "doctest not found; add doctest to pixi.toml dependencies")
    endif()

    if(HAVE_PTDATA)
        add_executable(test_archiveio tests/test_archiveio.cpp $<TARGET_OBJECTS:pointcore>)
        target_include_directories(test_archiveio PRIVATE src ${PTDATA_INCLUDE_DIR}
                                   ${DOCTEST_INCLUDE_DIR})
        target_link_libraries(test_archiveio ${PTDATA_LIBRARY} pthread)
        target_compile_features(test_archiveio PRIVATE cxx_std_20)
        add_test(NAME archiveio COMMAND test_archiveio)

        # Header-only: no pointcore, no ptdata. The wire contract must stay
        # testable even in a build without BUILD_POINT, because it is the only
        # guardrail on the 409-vs-404 agreement with the client repo.
        add_executable(test_pointwire tests/test_pointwire.cpp)
        target_include_directories(test_pointwire PRIVATE src ${DOCTEST_INCLUDE_DIR})
        target_compile_features(test_pointwire PRIVATE cxx_std_14)
        add_test(NAME pointwire COMMAND test_pointwire)

        add_executable(test_pointstore tests/test_pointstore.cpp $<TARGET_OBJECTS:pointcore>)
        target_include_directories(test_pointstore PRIVATE src ${PTDATA_INCLUDE_DIR}
                                   ${DOCTEST_INCLUDE_DIR})
        target_link_libraries(test_pointstore ${PTDATA_LIBRARY} pthread)
        target_compile_features(test_pointstore PRIVATE cxx_std_20)
        add_test(NAME pointstore COMMAND test_pointstore)
    endif()

    foreach(t base64url tdipath treeversion resultcache)
        add_executable(test_${t} tests/test_${t}.cpp $<TARGET_OBJECTS:core>)
        target_include_directories(test_${t} PRIVATE src ${XROOTD_INCLUDE_DIR}
                                   ${MDSPLUS_INCLUDE_DIR} ${DOCTEST_INCLUDE_DIR})
        target_link_directories(test_${t} PRIVATE ${MDSPLUS_LIB_DIR})
        target_link_libraries(test_${t} MdsIpShr)
        target_link_libraries(test_${t} pthread)
        add_test(NAME ${t} COMMAND test_${t})
    endforeach()

    # Links relaycore, not core: no MDSplus anywhere in the relay path.
    add_executable(test_mdsipsession tests/test_mdsipsession.cpp
                   $<TARGET_OBJECTS:relaycore>)
    target_include_directories(test_mdsipsession PRIVATE src ${DOCTEST_INCLUDE_DIR})
    target_link_libraries(test_mdsipsession pthread)
    add_test(NAME mdsipsession COMMAND test_mdsipsession)

    # Header-only against XRootD: XrdAccAuthorize is an abstract class, so the
    # test needs no XRootD library. The plugin .so itself is built only in
    # Containerfile.origin -- it ships in the origin image, not in any conda
    # package, so no BUILD_* option is added for it.
    add_executable(test_norename tests/test_norename.cpp src/NoRenameAuthz.cc)
    target_include_directories(test_norename PRIVATE src ${XROOTD_INCLUDE_DIR}
                               ${DOCTEST_INCLUDE_DIR})
    add_test(NAME norename COMMAND test_norename)

    # Call framing is the client transport's riskiest logic -- it turns a byte
    # stream with arbitrary chunking into whole calls -- and needs no server.
    add_executable(test_mdsipcall tests/test_mdsipcall.cpp src/MdsipCall.cc)
    target_include_directories(test_mdsipcall PRIVATE src ${DOCTEST_INCLUDE_DIR})
    add_test(NAME mdsipcall COMMAND test_mdsipcall)

    add_executable(test_httptunnel tests/test_httptunnel.cpp src/HttpTunnel.cc)
    target_include_directories(test_httptunnel PRIVATE src ${DOCTEST_INCLUDE_DIR})
    target_link_libraries(test_httptunnel CURL::libcurl)
    add_test(NAME httptunnel COMMAND test_httptunnel)

    add_executable(test_mdsipwire tests/test_mdsipwire.cpp)
    target_include_directories(test_mdsipwire PRIVATE src ${DOCTEST_INCLUDE_DIR})
    add_test(NAME mdsipwire COMMAND test_mdsipwire)

    add_executable(test_pelicanpath tests/test_pelicanpath.cpp src/PelicanPath.cc)
    target_include_directories(test_pelicanpath PRIVATE src ${DOCTEST_INCLUDE_DIR})
    add_test(NAME pelicanpath COMMAND test_pelicanpath)

    add_executable(test_mdsioserver tests/test_mdsioserver.cpp
                   src/MdsioServer.cc src/PelicanPath.cc)
    target_include_directories(test_mdsioserver PRIVATE src ${DOCTEST_INCLUDE_DIR})
    add_test(NAME mdsioserver COMMAND test_mdsioserver)

    add_executable(test_pelicansource tests/test_pelicansource.cpp
                   src/PelicanSource.cc src/HttpTunnel.cc)
    target_include_directories(test_pelicansource PRIVATE src ${DOCTEST_INCLUDE_DIR})
    target_link_libraries(test_pelicansource CURL::libcurl)
    add_test(NAME pelicansource COMMAND test_pelicansource)
endif()
