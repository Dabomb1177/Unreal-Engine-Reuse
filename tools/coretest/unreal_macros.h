// Names Unreal defines as macros. A core that uses one of them compiles alone and then
// breaks inside the engine, so the unity pass defines them (after the standard library).
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <queue>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

// Expands to an undeclared name, so the compiler error itself explains the problem.
#define check(...) THIS_NAME_IS_A_MACRO_IN_UNREAL
#define checkf(...) THIS_NAME_IS_A_MACRO_IN_UNREAL
#define verify(...) THIS_NAME_IS_A_MACRO_IN_UNREAL
#define ensure(...) THIS_NAME_IS_A_MACRO_IN_UNREAL
#define TEXT(...) THIS_NAME_IS_A_MACRO_IN_UNREAL
#define PI THIS_NAME_IS_A_MACRO_IN_UNREAL
#define INDEX_NONE THIS_NAME_IS_A_MACRO_IN_UNREAL
#define FORCEINLINE THIS_NAME_IS_A_MACRO_IN_UNREAL
#define TRUE THIS_NAME_IS_A_MACRO_IN_UNREAL
#define FALSE THIS_NAME_IS_A_MACRO_IN_UNREAL
#define IN THIS_NAME_IS_A_MACRO_IN_UNREAL
#define OUT THIS_NAME_IS_A_MACRO_IN_UNREAL
#define ERROR THIS_NAME_IS_A_MACRO_IN_UNREAL
#define NO_ERROR THIS_NAME_IS_A_MACRO_IN_UNREAL
#define GetObject THIS_NAME_IS_A_MACRO_IN_UNREAL
#define SendMessage THIS_NAME_IS_A_MACRO_IN_UNREAL
#define PlaySound THIS_NAME_IS_A_MACRO_IN_UNREAL
#define DrawText THIS_NAME_IS_A_MACRO_IN_UNREAL
#define near THIS_NAME_IS_A_MACRO_IN_UNREAL
#define far THIS_NAME_IS_A_MACRO_IN_UNREAL
#define small THIS_NAME_IS_A_MACRO_IN_UNREAL
