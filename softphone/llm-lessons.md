# Rules for the local model

- C++17 only: no starts_with, ends_with, std::span.
- char may be signed: convert to unsigned char before comparing byte values.
- UTF-8 truncation: test the first byte removed, not the last byte kept.
- Stream parsing: input arrives in arbitrary chunks; keep and bound the state
  between calls.
- Do not edit tests. Return the complete file.
