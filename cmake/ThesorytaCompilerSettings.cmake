# 컴파일러 공통 설정 (Axiontela 와 같은 규칙 — 같은 CRT · 같은 postfix 여야 한 프로세스에 같이 링크된다).
# 경고 플래그는 빌드 트리 전용 (소비자에게 전파하지 않는다).

if(NOT CMAKE_CXX_STANDARD)
    set(CMAKE_CXX_STANDARD 23)
endif()
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

set(CMAKE_DEBUG_POSTFIX d)

# Windows CRT: 기본 동적 CRT (/MD · /MDd) — Axiontela 패키지와 같아야 한다.
option(THESORYTA_MSVC_STATIC_RUNTIME "Use the static MSVC runtime (/MT)" OFF)
if(THESORYTA_MSVC_STATIC_RUNTIME)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
else()
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
endif()

add_library(thesoryta_warnings INTERFACE)
if(MSVC)
    target_compile_options(thesoryta_warnings INTERFACE /W4 /permissive- /Zc:__cplusplus /Zc:preprocessor)
    if(THESORYTA_WARNINGS_AS_ERRORS)
        target_compile_options(thesoryta_warnings INTERFACE /WX)
    endif()
else()
    target_compile_options(thesoryta_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
        -Wnon-virtual-dtor -Wold-style-cast -Woverloaded-virtual)
    # GCC 12+ 는 -O2/-O3 에서 std::variant 이동 경로에 거짓 maybe-uninitialized 를 낸다
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_compile_options(thesoryta_warnings INTERFACE -Wno-maybe-uninitialized)
    endif()
    if(THESORYTA_WARNINGS_AS_ERRORS)
        target_compile_options(thesoryta_warnings INTERFACE -Werror)
    endif()
endif()

add_library(thesoryta_sanitizers INTERFACE)
if(THESORYTA_ENABLE_SANITIZERS)
    if(MSVC)
        add_compile_options(/fsanitize=address)
        # 미리 빌드된 Axiontela 패키지는 ASan 없이 빌드된다. MSVC STL 의 컨테이너 주석 (annotate_string/vector) 은
        # 모든 오브젝트가 같아야 링크된다 — 섞일 때는 끈다 (Microsoft 문서의 방법). 힙 · 스택 · 해제 후 사용 검사는 그대로.
        if(NOT THESORYTA_AXIONTELA_MODE STREQUAL "SOURCE")
            add_compile_definitions(_DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
        endif()
    else()
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined)
        add_link_options(-fsanitize=address,undefined)
    endif()
endif()
if(THESORYTA_ENABLE_TSAN)
    if(MSVC)
        message(FATAL_ERROR "THESORYTA_ENABLE_TSAN: ThreadSanitizer is not available with MSVC")
    endif()
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif()
