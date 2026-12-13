cmake_minimum_required(VERSION 3.19)
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")

option(LUAU_ENABLE_TIME_TRACE "Build with Luau TimeTrace" OFF)
option(LSP_BUILD_ASAN "Build with ASAN" OFF)
option(LSP_STATIC_CRT "Link with the static CRT (/MT)" OFF)
option(LSP_BUILD_WITH_SENTRY "Build with Sentry (crash reporting)" OFF)
set(LSP_SENTRY_DSN "" CACHE STRING "Sentry endpoint owned by this distribution; required when LSP_BUILD_WITH_SENTRY is enabled")
option(LSP_WERROR "Warnings as errors" ON)
if (WIN32)
    option(LSP_KILL_BEFORE_LINK "Windows only: terminate processes running the CLI target executable before linking" OFF)
endif ()

set(LSP_VERSION "1.71.4L-alpha")
set(LSP_NAME "Luduvo Luau")

if (LSP_STATIC_CRT)
    set(LUAU_STATIC_CRT ON)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif ()

if (LUAU_ENABLE_TIME_TRACE)
    add_compile_definitions(LUAU_ENABLE_TIME_TRACE)
endif ()

project(Luau.LanguageServer LANGUAGES CXX)

# Everything needs to be c++17 only for MacOS' sake
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Sentry setup
if (LSP_BUILD_WITH_SENTRY)
    string(STRIP "${LSP_SENTRY_DSN}" LSP_SENTRY_DSN)
    if (LSP_SENTRY_DSN STREQUAL "")
        message(FATAL_ERROR "LSP_BUILD_WITH_SENTRY requires LSP_SENTRY_DSN to be explicitly configured for your own Sentry project. No upstream endpoint is provided.")
    endif ()
    include(FetchContent)
    set(SENTRY_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(SENTRY_BACKEND "crashpad" CACHE STRING "" FORCE)
    set(SENTRY_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(SENTRY_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SENTRY_BUILD_RUNTIMESTATIC ${LSP_STATIC_CRT} CACHE BOOL "" FORCE)
    set(SENTRY_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
    set(CRASHPAD_ENABLE_STACKTRACE ON CACHE BOOL "" FORCE)
    FetchContent_Declare(sentry
        URL https://github.com/getsentry/sentry-native/releases/download/0.11.0/sentry-native.zip
        URL_HASH SHA256=2946d5d13ef2aa791fc4cee3663658da78ad8b3260f6976e1fd8f6e237c14db0
    )
    FetchContent_MakeAvailable(sentry)
endif ()

add_subdirectory(luau)
add_library(Luau.LanguageServer STATIC)

# Bundle the same API snapshots that ship in the release archive.
set(LUDUVO_GENERATED_INCLUDE_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/luduvo")
file(GLOB LUDUVO_API_SNAPSHOTS LIST_DIRECTORIES true CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/scripts/luduvo/api-docs/[1-9]*")
set(LUDUVO_DEFINITION_CATALOGS "")
set(LUDUVO_DOCUMENTATION_CATALOGS "")
set(LUDUVO_RESOURCE_LEVEL 0)
foreach(snapshot IN LISTS LUDUVO_API_SNAPSHOTS)
    get_filename_component(level "${snapshot}" NAME)
    if(NOT IS_DIRECTORY "${snapshot}" OR NOT level MATCHES "^[1-9][0-9]*$")
        continue()
    endif()

    file(GLOB snapshot_files CONFIGURE_DEPENDS "${snapshot}/globalTypes.luduvo.*.d.luau"
        "${snapshot}/documentation.luduvo.json" "${snapshot}/resources.luduvo.json")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${snapshot_files})
    if(EXISTS "${snapshot}/globalTypes.luduvo.server.d.luau" AND EXISTS "${snapshot}/globalTypes.luduvo.client.d.luau")
        file(READ "${snapshot}/globalTypes.luduvo.server.d.luau" server_definitions)
        file(READ "${snapshot}/globalTypes.luduvo.client.d.luau" client_definitions)
        set(plugin_definition_literal "nullptr")
        if(EXISTS "${snapshot}/globalTypes.luduvo.plugin.d.luau")
            file(READ "${snapshot}/globalTypes.luduvo.plugin.d.luau" plugin_definitions)
            set(plugin_definition_literal "R\"LUDUVO(${plugin_definitions})LUDUVO\"")
        endif()
        string(APPEND LUDUVO_DEFINITION_CATALOGS
            "    {${level}u, R\"LUDUVO(${server_definitions})LUDUVO\", R\"LUDUVO(${client_definitions})LUDUVO\", ${plugin_definition_literal}},\n")
    endif()
    if(EXISTS "${snapshot}/documentation.luduvo.json")
        file(READ "${snapshot}/documentation.luduvo.json" documentation_contents)
        string(APPEND LUDUVO_DOCUMENTATION_CATALOGS
            "    {${level}u, R\"LUDUVO(${documentation_contents})LUDUVO\"},\n")
    endif()
    if(level GREATER LUDUVO_RESOURCE_LEVEL AND EXISTS "${snapshot}/resources.luduvo.json")
        set(LUDUVO_RESOURCE_LEVEL ${level})
        set(LUDUVO_RESOURCE_FILE "${snapshot}/resources.luduvo.json")
    endif()
endforeach()
configure_file(src/include/Platform/luduvo/in/LuduvoDefinitions.hpp.in "${LUDUVO_GENERATED_INCLUDE_DIR}/LuduvoDefinitions.hpp" @ONLY)
configure_file(src/include/Platform/luduvo/in/LuduvoDocumentation.hpp.in "${LUDUVO_GENERATED_INCLUDE_DIR}/LuduvoDocumentation.hpp" @ONLY)
file(READ "${LUDUVO_RESOURCE_FILE}" LUDUVO_RESOURCES)
configure_file(src/include/Platform/luduvo/in/LuduvoResources.hpp.in "${LUDUVO_GENERATED_INCLUDE_DIR}/LuduvoResources.hpp" @ONLY)
target_include_directories(Luau.LanguageServer PRIVATE "${LUDUVO_GENERATED_INCLUDE_DIR}")
add_executable(Luau.LanguageServer.CLI)
add_executable(Luau.LanguageServer.Test)
add_executable(Luau.LanguageServer.ContextSmoke EXCLUDE_FROM_ALL tests/LuduvoEditor.smoke.cpp)

if (MINGW)
    # Luduvo Luau has gotten big enough to make the compiler choke on the default object limit
    target_compile_options(Luau.LanguageServer PRIVATE -Wa,-mbig-obj)
    # LuduvoContext specifically also breaks MinGW since it exceeds the object limit because of how dang big it is
    set_source_files_properties(tests/LuduvoContext.test.cpp PROPERTIES COMPILE_OPTIONS -Wa,-mbig-obj)

    # Need to keep the Windows binaries usable outside the compiler's PATH
    target_link_options(Luau.LanguageServer.CLI PRIVATE -static)
endif ()

target_sources(Luau.LanguageServer PRIVATE
        src/LanguageServer.cpp
        src/JsonRpc.cpp
        src/Uri.cpp
        src/WorkspaceFileResolver.cpp
        src/Workspace.cpp
        src/TextDocument.cpp
        src/Logs.cpp
        src/AtomicFile.cpp
        src/Client.cpp
        src/DocumentationParser.cpp
        src/LuauExt.cpp
        src/LuauFileUtils.cpp
        src/IostreamHelpers.cpp
        src/Utils.cpp
        src/Flags.cpp
        src/Thread.cpp
        src/JsonTomlSyntaxParser.cpp
        src/CliConfigurationParser.cpp
        src/platform/AutoImports.cpp
        src/platform/ColorPresentation.cpp
        src/platform/LSPPlatform.cpp
        src/platform/PlatformDefinitionLoader.cpp
        src/platform/luduvo/LuduvoPlatform.cpp
        src/platform/luduvo/LuduvoSlang.cpp
        src/platform/luduvo/LuduvoNotifications.cpp
        src/platform/luduvo/LuduvoApiProfile.cpp
        src/platform/luduvo/LuduvoDefinitionResolver.cpp
        src/platform/luduvo/diagnostics/LuduvoDiagnostics.cpp
        src/platform/luduvo/diagnostics/LuduvoDiagnosticAdapter.cpp
        src/platform/luduvo/diagnostics/LuduvoDiagnosticRules.cpp
        src/platform/luduvo/diagnostics/LuduvoCustomDiagnostics.cpp
        src/platform/luduvo/diagnostics/LuduvoEventSchemaDiagnostics.cpp
        src/platform/luduvo/hover/LuduvoHoverAnalysis.cpp
        src/platform/luduvo/hover/LuduvoHoverRenderer.cpp
        src/platform/luduvo/hover/LuduvoHover.cpp
        src/platform/luduvo/LuduvoCompletion.cpp
        src/platform/luduvo/LuduvoColorProvider.cpp
        src/platform/luduvo/LuduvoBindings.cpp
        src/platform/luduvo/LuduvoBindingRecords.cpp
        src/platform/luduvo/LuduvoSymbols.cpp
        src/platform/luduvo/LuduvoTargetResolver.cpp
        src/platform/luduvo/LuduvoResourceCatalog.cpp
        src/platform/luduvo/schema/LuduvoSchemaIndex.cpp
        src/platform/luduvo/schema/LuduvoSchemaTypes.cpp
        src/platform/luduvo/schema/LuduvoSchemaService.cpp
        src/platform/luduvo/schema/LuduvoSchemaExports.cpp
        src/platform/luduvo/schema/LuduvoSchemaEdits.cpp
        src/platform/luduvo/context/LuduvoWorldDump.cpp
        src/platform/luduvo/context/LuduvoAutoDump.cpp
        src/platform/luduvo/context/LuduvoContextStore.cpp
        src/platform/luduvo/context/LuduvoContextHelper.cpp
        src/platform/luduvo/context/LuduvoContextInspection.cpp
        src/platform/luduvo/context/LuduvoContextLogProcessor.cpp
        src/platform/luduvo/context/LuduvoCommandLog.cpp
        src/platform/luduvo/context/LuduvoStudioContext.cpp
        src/platform/luduvo/context/LuduvoProcessIdentity.cpp
        src/platform/luduvo/context/LuduvoContextReport.cpp
        src/platform/luduvo/context/LuduvoContextLogs.cpp
        src/platform/luduvo/context/LuduvoContextProvider.cpp
        src/platform/StringRequireAutoImporter.cpp
        src/platform/StringRequireSuggester.cpp
        src/platform/roblox/InstanceRequireAutoImporter.cpp
        src/platform/roblox/RobloxCodeAction.cpp
        src/platform/roblox/RobloxColorProvider.cpp
        src/platform/roblox/RobloxCompletion.cpp
        src/platform/roblox/RobloxFileResolver.cpp
        src/platform/roblox/RobloxLanguageServer.cpp
        src/platform/roblox/RobloxLuauExt.cpp
        src/platform/roblox/RobloxSourcemap.cpp
        src/platform/roblox/RobloxStringRequireSuggester.cpp
        src/platform/roblox/RobloxSourceNode.cpp
        src/platform/roblox/RobloxStudioPlugin.cpp
        src/operations/Diagnostics.cpp
        src/operations/CommentDirectiveCompletion.cpp
        src/operations/Completion.cpp
        src/operations/DocumentSymbol.cpp
        src/operations/DocumentLink.cpp
        src/operations/ColorProvider.cpp
        src/operations/GotoDefinition.cpp
        src/operations/HoverSubject.cpp
        src/operations/Hover.cpp
        src/operations/SignatureHelp.cpp
        src/operations/References.cpp
        src/operations/Rename.cpp
        src/operations/InlayHints.cpp
        src/operations/SemanticTokens.cpp
        src/operations/CodeAction.cpp
        src/operations/Refactoring.cpp
        src/operations/WorkspaceSymbol.cpp
        src/operations/FoldingRange.cpp
        src/operations/CallHierarchy.cpp
        src/operations/Bytecode.cpp
        src/operations/RequireGraph.cpp
        src/operations/OnTypeFormatting.cpp
        src/transport/PipeTransport.cpp
        src/transport/StdioTransport.cpp
        src/Plugin/SourceMapping.cpp
        src/Plugin/PluginTextDocument.cpp
        src/Plugin/PluginRuntime.cpp
        src/Plugin/PluginManager.cpp
        src/Plugin/PluginLuaApi.cpp
        src/Plugin/PluginDefinitions.cpp
        extern/glob/match.cpp
)

target_sources(Luau.LanguageServer.CLI PRIVATE
        src/main.cpp
        src/AnalyzeCli.cpp
)

target_sources(Luau.LanguageServer.Test PRIVATE
        tests/main.cpp
        tests/Fixture.cpp
        tests/TempDir.cpp
        tests/TestClient.cpp
        tests/Autocomplete.test.cpp
        tests/AutoImports.test.cpp
        tests/Bytecode.test.cpp
        tests/MagicFunctions.test.cpp
        tests/Documentation.test.cpp
        tests/TextDocument.test.cpp
        tests/Uri.test.cpp
        tests/Utils.test.cpp
        tests/WorkspaceFileResolver.test.cpp
        tests/SemanticTokens.test.cpp
        tests/Sourcemap.test.cpp
        tests/References.test.cpp
        tests/Rename.test.cpp
        tests/ColorProvider.test.cpp
        tests/LuauExt.test.cpp
        tests/CliConfigurationParser.test.cpp
        tests/Hover.test.cpp
        tests/LanguageServer.test.cpp
        tests/InlayHints.test.cpp
        tests/JsonTomlSyntaxParser.test.cpp
        tests/Definitions.test.cpp
        tests/SignatureHelp.test.cpp
        tests/Diagnostics.test.cpp
        tests/LuduvoDiagnostics.test.cpp
        tests/LuduvoSchemas.test.cpp
        tests/Logs.test.cpp
        tests/LuduvoContext.test.cpp
        tests/LuduvoNotifications.test.cpp
        tests/GoToDefinition.test.cpp
        tests/Glob.test.cpp
        tests/Workspace.test.cpp
        tests/WorkspaceSymbol.test.cpp
        tests/RequireGraph.test.cpp
        tests/OnTypeFormatting.test.cpp
        tests/AnalyzeCli.test.cpp
        tests/CodeAction.test.cpp
        tests/Plugin.test.cpp
        tests/Refactoring.test.cpp
        src/AnalyzeCli.cpp # For testing
)

# TODO: Set Luau.Analysis at O2 to speed up debugging
if (MSVC)
    list(APPEND LUAU_LSP_OPTIONS /W3 /D_CRT_SECURE_NO_WARNINGS /bigobj)
    if (CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        list(APPEND LUAU_LSP_OPTIONS "/EHsc") # The CMake clang-cl target doesn't enable exceptions by default
    else ()
        list(APPEND LUAU_LSP_OPTIONS /MP) # Distribute compilation across multiple cores; doesn't work with clang-cl
    endif ()
else ()
    list(APPEND LUAU_LSP_OPTIONS -Wall)
endif ()

# Ban C++20 extensions just in case the earlier C++17 mode is not sufficient. We are C++17 only now, not C++17 or higher
if (CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    if (MSVC)
        list(APPEND LUAU_LSP_OPTIONS /clang:-Werror=c++20-extensions)
    else ()
        list(APPEND LUAU_LSP_OPTIONS -Werror=c++20-extensions)
    endif ()
elseif (CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    list(APPEND LUAU_LSP_OPTIONS -pedantic-errors)
elseif (MSVC)
    list(APPEND LUAU_LSP_OPTIONS /permissive-)
endif ()

if (LSP_WERROR)
    if (MSVC)
        list(APPEND LUAU_LSP_OPTIONS /WX) # Warnings are errors
    else ()
        list(APPEND LUAU_LSP_OPTIONS -Werror) # Warnings are errors
    endif ()
endif ()

if (LSP_BUILD_ASAN)
    if (MSVC)
        set(ASAN_FLAG /fsanitize=address)
    else ()
        set(ASAN_FLAG -fsanitize=address)
    endif ()

    list(APPEND LUAU_LSP_OPTIONS ${ASAN_FLAG})

    set(LUAU_ASAN_TARGETS Luau.Ast Luau.Analysis Luau.Compiler Luau.Config Luau.VM Luau.CodeGen Luau.Common)
    foreach (TARGET_NAME IN LISTS LUAU_ASAN_TARGETS)
        target_compile_options(${TARGET_NAME} PRIVATE ${ASAN_FLAG})
    endforeach ()

    if (NOT MSVC)
        foreach (TARGET_NAME IN LISTS LUAU_ASAN_TARGETS ITEMS Luau.LanguageServer Luau.LanguageServer.CLI Luau.LanguageServer.Test Luau.LanguageServer.ContextSmoke)
            target_link_options(${TARGET_NAME} PRIVATE ${ASAN_FLAG})
        endforeach ()
    endif ()
endif ()

set(EXTERN_INCLUDES extern/json/include extern/glob/include extern/argparse/include extern/toml/include extern/ryml/include)

target_compile_features(Luau.LanguageServer PUBLIC cxx_std_17)
target_compile_options(Luau.LanguageServer PRIVATE ${LUAU_LSP_OPTIONS})
target_compile_definitions(Luau.LanguageServer PUBLIC
    LSP_VERSION="${LSP_VERSION}"
    LSP_NAME="${LSP_NAME}"
    $<$<BOOL:${LSP_BUILD_WITH_SENTRY}>:LSP_BUILD_WITH_SENTRY>
)
target_include_directories(Luau.LanguageServer PUBLIC src/include)
target_include_directories(Luau.LanguageServer SYSTEM PUBLIC ${EXTERN_INCLUDES})
target_link_libraries(Luau.LanguageServer PRIVATE Luau.Ast Luau.Analysis Luau.Compiler Luau.VM Luau.CodeGen)
if(WIN32)
    target_link_libraries(Luau.LanguageServer PRIVATE ws2_32 iphlpapi advapi32)
elseif(APPLE)
    find_library(LSP_COREFOUNDATION CoreFoundation REQUIRED)
    target_link_libraries(Luau.LanguageServer PRIVATE "${LSP_COREFOUNDATION}")
endif()

set_target_properties(Luau.LanguageServer.CLI PROPERTIES OUTPUT_NAME luduvo-lsp)
target_compile_options(Luau.LanguageServer.CLI PRIVATE ${LUAU_LSP_OPTIONS})
target_include_directories(Luau.LanguageServer.CLI PRIVATE src/include)
target_include_directories(Luau.LanguageServer.CLI SYSTEM PRIVATE ${EXTERN_INCLUDES})
target_link_libraries(Luau.LanguageServer.CLI PRIVATE Luau.LanguageServer Luau.Analysis)

target_compile_options(Luau.LanguageServer.ContextSmoke PRIVATE ${LUAU_LSP_OPTIONS})
target_link_libraries(Luau.LanguageServer.ContextSmoke PRIVATE Luau.LanguageServer)
set_target_properties(Luau.LanguageServer.ContextSmoke PROPERTIES OUTPUT_NAME luduvo-context-editor-smoke)

if (WIN32 AND LSP_KILL_BEFORE_LINK)
    find_program(LSP_POWERSHELL_EXECUTABLE NAMES powershell pwsh REQUIRED)
    add_custom_command(
        TARGET Luau.LanguageServer.CLI PRE_LINK
        COMMAND "${LSP_POWERSHELL_EXECUTABLE}"
            -NoLogo
            -NoProfile
            -NonInteractive
            -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/scripts/luduvo/StopLspProcessesBeforeLink.ps1"
            -TargetPath "$<TARGET_FILE:Luau.LanguageServer.CLI>"
        COMMENT "Stopping processes that are using $<TARGET_FILE_NAME:Luau.LanguageServer.CLI>"
        VERBATIM
    )
endif ()

target_compile_options(Luau.LanguageServer.Test PRIVATE ${LUAU_LSP_OPTIONS})
target_include_directories(Luau.LanguageServer.Test PRIVATE tests)
set_property(SOURCE tests/Fixture.cpp APPEND PROPERTY COMPILE_DEFINITIONS LUAU_LSP_TESTDATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/testdata")
target_include_directories(Luau.LanguageServer.Test SYSTEM PRIVATE ${EXTERN_INCLUDES} extern/doctest)
target_link_libraries(Luau.LanguageServer.Test PRIVATE Luau.Ast Luau.Analysis Luau.LanguageServer)

if (LSP_BUILD_WITH_SENTRY)
    target_compile_definitions(Luau.LanguageServer.CLI PRIVATE LSP_SENTRY_DSN="${LSP_SENTRY_DSN}")
    target_link_libraries(Luau.LanguageServer PRIVATE sentry)
    target_link_libraries(Luau.LanguageServer.CLI PRIVATE sentry)

    add_custom_command(
            TARGET Luau.LanguageServer.CLI POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:crashpad_handler>"
            "$<TARGET_FILE_DIR:Luau.LanguageServer.CLI>"
            COMMENT "Copying crashpad_handler to output directory"
    )
endif ()
