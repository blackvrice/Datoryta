# 로드맵

0.1.0 이후는 모두 **Planned**입니다. 실제 구현과 검증 결과에 따라 나눕니다. 기능 수를 늘리려고 일관성과 안정성을 낮추지 않습니다.

## 0.1.0 — Storage Foundation

저장 엔진, 파일 포맷, 페이지·버퍼 관리, Key-Value, 컬렉션, B+ Tree, 단일 쓰기 트랜잭션, WAL, 복구, 백업, C ABI, CLI, 패키지.
상태는 [README](README.md#010-기능-상태)와 [CHANGELOG](CHANGELOG.md)에 있습니다.

## 0.2.0 — Structured Data

먼저 할 일 (0.1.0에서 드러난 것):

1. 버퍼 풀이 잠금 밖에서 디스크를 읽게 바꾸기. 지금은 데이터가 캐시보다 크면 동시 읽기가 직렬화됩니다
2. 전원 차단 시험 또는 쓰기 순서 시뮬레이션, 메모리 할당 실패 주입
3. macOS와 ARM64 실제 검증, 의존 SDK의 공개 URL
4. Compact / Vacuum

기능: 데이터 타입, Schema, Table, Column, Primary Key, Secondary·Composite Index, Unique·Null Constraint, 데이터 마이그레이션,
QueryBuilder, 필터와 정렬.

## 0.3.0 — Relational Database

SQL Parser와 AST, Query Planner·Executor, CREATE·SELECT·INSERT·UPDATE·DELETE, JOIN, GROUP BY, Aggregate, Foreign Key, View.
지원하는 SQL 문법 범위를 명시합니다.

## 0.4.0 — Advanced Transaction

MVCC, Snapshot Isolation(커밋이 읽기를 기다리지 않음), Multi Writer, Savepoint, Lock Manager, Deadlock Detection, Online Backup,
WAL 델타 기록. 저장 포맷과 복구 모델에 주는 영향을 먼저 검토합니다.

## 0.5.0 — Document and Search

JSON Document, Nested Object, Document Query, Full-Text Search, Inverted Index, 다국어 검색.

## 0.6.0 — TimeSeries and Analytics

고속 Append, 시간 범위 검색, Retention, Downsampling, 열 지향 저장, 집계와 통계, Computoryta 선택 연동.

## 0.7.0 — Vector Database

Vector Storage·Index, Cosine·Euclidean·Dot Product, ANN(HNSW), Metadata Filtering, Mathoryta·Computoryta·Neuroryta 연동.

## 0.8.0 — Database Server

Client / Server, Nexoryta, 연결 관리, 인증과 권한, Cryptoryta(저장·네트워크 암호화), Remote Query.

## 0.9.0 — Production and Performance

SIMD, 병렬 쿼리, 메모리 매핑, 페이지 압축, 캐싱 최적화, 보안 검토, 장애 복구 검증 확대, 크로스 플랫폼 실기 검증, C ABI 안정화, Nova 연동.

## 1.0.0 — Production Release

안정적인 C++ API, C ABI, 파일 포맷. 마이그레이션 정책, 운영·복구 문서, 공식 배포, 장기 지원.

## 1.x — Distributed Database

Replication, Read Replica, Sharding, Distributed Query·Transaction, Consensus, High Availability, 자동 장애 조치, Point-in-Time Recovery, 분산 백업.
