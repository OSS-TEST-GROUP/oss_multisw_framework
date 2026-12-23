# 릴리스 조합

이 디렉토리는 **어느 저장소 버전끼리 맞는가**를 기록한다.

## 왜 필요한가

`MINOR`·`PATCH` 는 저장소마다 독립적으로 올라간다
([태깅 룰](../policy/tagging-rules-guide.md) §1-3 규칙 2). 저장소별 개발 주기가
다르니 번호를 억지로 묶지 않는 편이 맞다. 대신 **번호만 보고는 호환 조합을 알 수
없어지므로** 그 정보를 한 파일에 모은다.

## 파일

| 파일 | 내용 |
|---|---|
| [`combinations.yaml`](./combinations.yaml) | 검증된 버전 조합 이력. 최신이 맨 위 |

## 갱신 시점

**태그를 찍을 때마다** `combinations.yaml` 최상단에 항목을 추가한다
(태깅 룰 §4 릴리스 체크리스트에 포함돼 있다).

```yaml
- date: 2026-10-15
  summary: "무엇이 바뀌었는지 한 줄"
  verified: false
  verified_note: ""
  components:
    oss_multisw_framework: { tag: v0.3.0, commit: abcd1234 }
    # … 변경이 없는 저장소도 그 시점의 태그를 그대로 적는다 (조합이 완결되도록)
```

변경이 없는 저장소도 **반드시 적는다.** 조합표의 목적이 "그 시점에 무엇끼리 맞았는가"이므로,
빠진 항목이 있으면 조합이 성립하지 않는다.

## `verified` 필드

태그를 찍은 것과 **통합 검증을 통과한 것**은 다르다.

- `verified: false` — 태그는 찍혔으나 통합 검증 전
- `verified: true` — 조합으로 통합 검증 통과. `verified_note` 에 근거를 적는다
  (검증 일자·환경·이슈 번호 등)

공동 개발 기관에는 **`verified: true` 조합을 권장**한다.
