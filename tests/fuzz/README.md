# 퍼저

`fuzz_package.cpp` — `.tpack` 리더를 무작위로 바꾼 입력으로 친다 (열기 · 전체 읽기 · 부분 읽기 · 메타데이터 · 검증).

- 기본 빌드: 결정적 변형 루프 (`ThesorytaFuzzPackage <반복 수> [씨앗]`). `ctest -L fuzz` 가 3000 번 돈다.
  같은 씨앗 = 같은 입력이므로 실패를 다시 만들 수 있다.
- libFuzzer (Clang): `-DTHESORYTA_LIBFUZZER -fsanitize=fuzzer,address` 로 같은 파일을 컴파일하면
  `LLVMFuzzerTestOneInput` 진입점이 된다. 이 저장소의 CMake 에는 아직 그 대상이 없다 (docs/ROADMAP.md).

통과 기준: 충돌 · 무한 루프 · 경계 밖 접근 (ASan) 이 없을 것. 실패는 `Result` 오류로 돌아와야 한다.
