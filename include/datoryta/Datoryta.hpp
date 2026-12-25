#pragma once
// Datoryta — 크로스 플랫폼 C++23 임베디드 데이터 저장 SDK. 전체 C++ 공개 API.
// C ABI 는 <datoryta/c_api/datoryta.h> 를 따로 포함한다.

#include <datoryta/core/Version.hpp>
#include <datoryta/core/Export.hpp>
#include <datoryta/core/Types.hpp>
#include <datoryta/core/Error.hpp>
#include <datoryta/core/Limits.hpp>
#include <datoryta/core/KeyEncoding.hpp>
#include <datoryta/core/VersionInfo.hpp>
#include <datoryta/storage/StorageBackend.hpp>
#include <datoryta/database/Options.hpp>
#include <datoryta/database/Transaction.hpp>
#include <datoryta/database/Collection.hpp>
#include <datoryta/database/Database.hpp>
#include <datoryta/database/SecondaryIndex.hpp>
#include <datoryta/database/SchemaValidator.hpp>
#include <datoryta/maintenance/Integrity.hpp>
#include <datoryta/maintenance/Backup.hpp>
