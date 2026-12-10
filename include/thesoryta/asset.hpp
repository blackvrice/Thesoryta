#pragma once
// Thesoryta 묶음 헤더 — Thesoryta::Asset (모든 모듈) 을 링크할 때.
// 모듈 하나만 쓸 때는 그 모듈의 헤더만 포함하고 Thesoryta::<Module> 만 링크한다 (docs/ARCHITECTURE.md).

#include <thesoryta/core/Checked.hpp>
#include <thesoryta/core/ContentHash.hpp>
#include <thesoryta/core/Ids.hpp>
#include <thesoryta/core/Limits.hpp>
#include <thesoryta/core/Types.hpp>
#include <thesoryta/core/Version.hpp>

#include <thesoryta/vfs/FileProvider.hpp>
#include <thesoryta/vfs/LocalFileProvider.hpp>
#include <thesoryta/vfs/MemoryFileProvider.hpp>
#include <thesoryta/vfs/RandomAccessFile.hpp>
#include <thesoryta/vfs/VirtualFileSystem.hpp>
#include <thesoryta/vfs/VirtualPath.hpp>

#include <thesoryta/registry/AssetIndex.hpp>
#include <thesoryta/registry/AssetRegistry.hpp>
#include <thesoryta/registry/FormatDetection.hpp>
#include <thesoryta/registry/Metadata.hpp>

#include <thesoryta/dependency/DependencyGraph.hpp>

#include <thesoryta/cache/CacheKey.hpp>
#include <thesoryta/cache/DiskCache.hpp>
#include <thesoryta/cache/MemoryCache.hpp>

#include <thesoryta/package/Compression.hpp>
#include <thesoryta/package/Package.hpp>
#include <thesoryta/package/PackageFileProvider.hpp>

#include <thesoryta/watcher/FileWatcher.hpp>

#include <thesoryta/manager/AssetLoader.hpp>
#include <thesoryta/manager/AssetManager.hpp>
