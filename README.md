# 한빛 (Hanbit)

Unreal Engine 5.9로 개발한 Windows용 3인칭 싱글플레이 게임입니다. 한빛역에서 출발해 도심을 자유롭게 탐색하고, 차량을 운전하거나 아지트를 공략할 수 있습니다. [플레이 안내](Docs/Demo.txt)에서 키보드·마우스와 게임패드 조작법을 확인할 수 있습니다.

이 저장소는 **소스 코드 검토용 제출본**입니다. Game Animation Sample을 바탕으로 구현한 C++ 모듈과 프로젝트 설정, 제작 및 검증 스크립트를 담았습니다. Unreal Engine, Fab 및 MetaHuman 원본, 맵과 블루프린트, 플러그인 콘텐츠, 실행 파일은 포함하지 않습니다. 전체 게임 실행과 에디터 테스트에는 별도의 원본 프로젝트가 필요합니다.

## 구현 살펴보기

| 기능 | 구현 내용 | 주요 코드 |
| --- | --- | --- |
| 아지트 | 조직원 사이에 목격 위치를 공유하고 사거리와 엄폐 상태에 따라 추격과 사격을 전환합니다. | [아지트](Game/Source/SDB/Private/AI/SDBHideout.cpp) · [적 AI](Game/Source/SDB/Private/AI/SDBEnemyComponent.cpp) |
| 경찰 | 시민의 목격과 신고, 수배 단계, 순찰차 출동과 수색을 처리합니다. | [사건 처리](Game/Source/SDB/Private/AI/SDBCityAI.cpp) · [수배](Game/Source/SDB/Private/AI/SDBWantedComponent.cpp) |
| 교통 | 주차 차량을 미리 배치하고 보행자 충돌 때 충격량에 따라 피해와 랙돌 반응을 적용합니다. | [교통](Game/Source/SDB/Private/World/SDBHanbitTrafficSubsystem.cpp) · [충돌](Game/Source/SDB/Private/Vehicles/SDBVehiclePedestrianImpacts.cpp) |
| 전투 | 근접 공격과 방어, 사격과 재장전, 부위별 피격을 처리합니다. | [격투](Game/Source/SDB/Private/Combat/SDBFightComponent.cpp) · [총기](Game/Source/SDB/Private/Weapons/SDBWeaponComponent.cpp) |
| 화면과 입력 | 지도, 목적지 안내, 상점과 설정 화면에 현재 입력 장치에 맞는 조작 키를 표시합니다. | [UI](Game/Source/SDB/Private/UI) · [플레이어](Game/Source/SDB/Private/Player) |

## 테스트

[원거리 교전과 경찰 출동](Tools/Core/Test-RaidResponse.py) 테스트는 사선을 막은 상태와 열린 상태의 발사 횟수, 조직원의 접근 거리, 가해자에 따른 수배 단계를 확인합니다. [차량 테스트](Tools/Core/Test-Feedback.py)는 접근 전후 주차 차량의 위치와 탑승 후 상태를 비교합니다. 두 테스트는 Unreal Editor의 플레이 모드에서 실행하도록 작성했습니다.
