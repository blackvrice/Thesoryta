#pragma once
// Thesoryta 공통 타입 (Core 모듈). Axiontela 의 정수 별칭 · Error · Result 를 그대로 쓴다 — 다시 만들지 않는다.
//
//   thesoryta::Result<T>  = std::expected<T, axiontela::Error>
//   실패할 수 있는 공개 함수는 Result 를 돌려준다. SDK 코드는 예외를 밖으로 내보내지 않는다.
//
// 스레드 안전: 이 헤더의 타입은 값 타입이다 — 서로 다른 객체는 동시에 써도 된다.

#include <axiontela/base/Error.hpp>
#include <axiontela/base/Types.hpp>

#include <thesoryta/core/Version.hpp>

namespace thesoryta::inline THESORYTA_ABI_NAMESPACE {

using axiontela::f32;
using axiontela::f64;
using axiontela::i16;
using axiontela::i32;
using axiontela::i64;
using axiontela::i8;
using axiontela::u16;
using axiontela::u32;
using axiontela::u64;
using axiontela::u8;
using axiontela::usize;

using axiontela::Error;
using axiontela::ErrorCode;
using axiontela::makeError;
using axiontela::makeSystemError;
template <class T>
using Result = axiontela::Result<T>;

} // namespace thesoryta
