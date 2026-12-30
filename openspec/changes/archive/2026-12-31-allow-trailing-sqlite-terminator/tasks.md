# Tasks

## 1. Definition comparison

- [x] 1.1 Accept a single optional final terminator symmetrically. Cover SC1–SC8 with token comparisons and a temporary SQLite database.
- [x] 1.2 Run regression, sanitizer and Release checks. Verify scope, ADRs, links and strict OpenSpec consistency before archival.

## Verification

- SC1–SC3, SC6 and SC7 passed in `SQLiteDefinitionTest.OnlyOneFinalTerminatorIsOptional`. This includes both orders, comments, repeated terminators and quoted text.
- SC4, SC5 and SC8 passed in `SQLiteTest.CatalogDefinitionsAcceptOptionalTerminator` using the actual table and trigger from an isolated database.
- Windows x64 Debug passed 381/381 including all 379 prior cases. The x86 client-only Release passed 276/276.
- Linux x64 under WSL passed 386/386 in each of Debug, ASan and UBSan. No sanitizer findings. Both x64 Release builds were uninstrumented. No native macOS run.
- Strict validation passed for the change and all 21 specifications. ADR 0006 remains Accepted.
