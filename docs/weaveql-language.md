# WeaveQL language reference

A program filters whole log events. A standalone expression can narrow a
navigation search within a program. The [tutorial](weaveql-examples.md)
contains complete queries. Code snippets below are grammar rules,
expression fragments or C++ unless explicitly labeled.

## Grammar

EBNF uses braces for repetition, brackets for optional material, quoted
terminals, a comma for sequence and a vertical bar for alternatives.
Keywords and identifier resolution ignore ASCII case. The parser recognizes
keywords by position. The function names below are recognized before an
opening parenthesis. Date and tod are special after a dot.

~~~ebnf
program    = { "LET", variable, "=", expr, ";" }, expr, [ ";" ], EOF ;
standalone = expr, EOF ;
expr       = andExpr, { "OR", andExpr } ;
andExpr    = negation, { "AND", negation } ;
negation   = { "NOT" }, test ;
test       = comparison, { "IS", [ "NOT" ], "NULL" } ;
comparison = bits, [ ( equality, bits | order, bits, { order, bits }
                     | [ "NOT" ], ( "IN", candidates | match, bits ) ),
                     [ "NOCASE" ] ] ;
equality   = "=" | "!=" | "<>" ;
order      = "<" | "<=" | ">" | ">=" ;
match      = "LIKE" | "CONTAINS" | "STARTS", "WITH" | "ENDS", "WITH" ;
candidates = "(", [ arguments ], ")" | bits ;
bits       = sum, { ( "&" | "|" | "^" | "<<" | ">>" ), sum } ;
sum        = product, { ( "+" | "-" ), product } ;
product    = concat, { ( "*" | "/" | "%" ), concat } ;
concat     = unary, { "||", unary } ;
unary      = { "+" | "-" | "~" }, postfix ;
postfix    = primary, { ".", ( name | "(", name, { ",", name }, ")" ) } ;
primary    = literal | variable | constant | name | call | selection
           | "[", [ arguments ], "]" | "(" , ")"
           | "(", expr, [ ",", [ arguments ] ], ")" ;
arguments  = expr, { ",", expr } ;
call       = functionName, "(", [ arguments ], ")" ;
selection  = "{", [ expr ], [ "ORDER", "BY", term, { ",", term } ],
             [ "LIMIT", integer ], "}" ;
term       = expr, [ "ASC" | "DESC" ] ;
variable   = "$", name ;
constant   = "@", name ;
name       = letter, { letter | digit } ;
letter     = "A"…"Z" | "a"…"z" | "_" ;
digit      = "0"…"9" ;
literal    = "TRUE" | "FALSE" | "NULL" | integer | real | duration
           | date | clock | timestamp | string | escaped | binary | uuid ;
integer    = digits | "0x", hex, { [ "_" ], hex }
           | "0b", bit, { [ "_" ], bit } ;
bit        = "0" | "1" ;
hex        = digit | "a"…"f" | "A"…"F" ;
digits     = digit, { [ "_" ], digit } ;
real       = digits, ( ".", digits, [ exponent ] | exponent ) ;
exponent   = "e", [ "+" | "-" ], digits ;
duration   = amount, unit, { amount, unit } ;
amount     = digits, [ ".", digits ] ;
unit       = "w" | "d" | "h" | "m" | "s" | "ms" | "us" | "ns" ;
date       = "@", ymd ;
clock      = "@", hms ;
timestamp  = "@", ymd, "T", hms, [ "Z" | ( "+" | "-" ), hhmm ] ;
two        = digit, digit ;
ymd        = two, two, "-", two, "-", two ;
hhmm       = two, ":", two ;
hms        = hhmm, [ ":", two, [ ".", fraction ] ] ;
fraction   = digit, { digit } ;
string     = "'", { plain | "''" }, "'" ;
escaped    = "E'", { unescaped | "''" | escape }, "'" ;
binary     = "X'", { hex, hex }, "'" ;
uuid       = "U'", hex8, "-", hex4, "-", hex4, "-", hex4, "-", hex8, hex4, "'" ;
hex4       = hex, hex, hex, hex ;
hex8       = hex4, hex4 ;
~~~

The complete functionName set is COUNT, FIRST, LAST, SINGLE, EXISTS,
MIN, MAX, SUM, AVG, LENGTH, SUBSTRING, LOWER, UPPER, TRIM, CONCAT, ABS,
ROUND, FLOOR, CEIL, SQRT, POWER, CONTAINS, STARTS_WITH, ENDS_WITH and LIKE.
Plain characters, unescaped characters and escape forms are defined below.
EOF denotes the end of input.

The lexer consumes one variable, constant or literal without intervening
trivia. A parenthesis immediately following IN always opens a candidate
list. Other lists use brackets. A comma distinguishes `(pid,)` from
grouping. `()` is an empty tuple. There is no trailing comma after
multiple elements. The main predicate has no ORDER BY, LIMIT, projection
or pagination syntax. A subquery may be empty or just contain ordering
and a limit. LIMIT is a nonnegative integer literal through INT64_MAX.

## Tokens and values

- Input is UTF-8. ASCII space, horizontal and vertical tabs, form feed,
  CR and LF separate tokens. Outside literals, `--` skips through the
  end of the line and `/* ... */` ends at the first closing delimiter.
- Integer literals are signed 64-bit values. Use `0xDEAD_BEEF`, `0b1010`
  or `1_000`. Separators go only between digits in the same part.
  `1.25e-6` and `2E+10` are locale-independent finite doubles.
  A sign outside the exponent is a prefix operator. Prefixes, units,
  exponent letters, T and Z accept either ASCII case.
- Plain characters are Unicode scalars other than an apostrophe.
  Double an apostrophe to quote it. Backslashes in `'C:\Logs'` are literal.
  In an E string the unescaped characters also exclude backslash. The
  complete escapes are `\n`, `\r`, `\t`, `\\`, `\'`, `\uHHHH` and
  `\UHHHHHHHH` with hexadecimal H. Surrogates and values above U+10FFFF
  are invalid. `E'a\u0000b'` contains an embedded zero.
- `X'00FF'` is two bytes and `X''` is empty. UUIDs have 8-4-4-4-12
  hexadecimal digits. TRUE, FALSE and NULL are Boolean or null literals.
- Named Severity constants in increasing order are `@trace`, `@debug`,
  `@info`, `@warning`, `@error`, `@critical`, `@fatal`, `@system` (0–7).
  They retain their own type.
- A date such as `@2026-12-01` must be Gregorian. Without @ the digits and
  minus signs form arithmetic. `@14:30`, `@14:30:15` and
  `@14:30:15.123456789` denote times from midnight. Hours are 00–23,
  minutes and seconds 00–59 and the fraction has one through nine digits.
  `@2026-12-01T14:30` uses the execution offset. Suffix Z means UTC and
  ±HH:MM supplies a fixed offset. In `@2026-12-01T14:30-1h` the minus
  begins subtraction. A full signed HH:MM suffix belongs to the instant.
- Durations use elapsed weeks, days, hours, minutes, seconds, milliseconds,
  microseconds and nanoseconds, strictly largest to smallest, without
  duplicates. Only the final component may have a fraction. `1h30m`,
  `1.5h`, `3m20s500ms` and `1.001ms` convert by decimal integer arithmetic.
  Reject sub-nanosecond residues and signed overflow. Days are 86,400
  seconds, weeks seven days. Months and years are unavailable.

## Precedence and associativity

From strongest to weakest. Parentheses group an expression. Function calls
and literal constructors are primary expressions.

| Level | Syntax | Association |
| --- | --- | --- |
| 11 | `.field`, `.(field, field)`, `.date`, `.tod` | Left |
| 10 | Prefix `+`, `-`, `~` | Right |
| 9 | `\|\|` concatenation | Left |
| 8 | `*`, `/`, `%` | Left |
| 7 | `+`, `-` | Left |
| 6 | `&`, `\|`, `^`, `<<`, `>>` | Left |
| 5 | Equality, ordered comparison, IN, LIKE, CONTAINS, STARTS WITH, ENDS WITH and their negative forms | One comparison or ordered chain |
| 4 | IS NULL, IS NOT NULL | Postfix |
| 3 | NOT | Right |
| 2 | AND | Left |
| 1 | OR | Left |

NOCASE terminates a level 5 comparison and applies to that comparison
only. For an ordered chain every edge must have a comparable text leaf.
Prefix NOT applies to the entire comparison and any following NULL
tests. For example, `NOT pid IN (1, 2)` means `NOT (pid IN (1, 2))`.
Repeated NULL tests apply from left to right. A completed comparison
(including an IN candidate list or NOCASE) or NULL test can take further
NULL tests, AND or OR. Group it before applying a tighter operator.

Use `TRUE = (NOT FALSE)`, `(local_time IS NULL) = TRUE` and
`TRUE = (NOT (FALSE = FALSE))` to compare Boolean results. Consecutive
equality operators and mixed equality and ordering require grouping.
An ordered chain parses as a single expression. Analysis then checks
direction and operand types. These rules apply inside LET, selections
and standalone navigation expressions as well.

A minus immediately before an integer or duration magnitude of 2^63 constructs its signed
minimum. Elsewhere signs are operators. Binary minus followed by a
negative operand needs whitespace to avoid opening a line comment.

## Event fields

| Field | Type and meaning |
| --- | --- |
| storage_id | UUID of local storage |
| counter, record_crc, ring | Integer source sequence, checksum and ring |
| received_ns, time_base | Timestamp of receipt and timestamp base |
| monotonic_ns | Duration since boot |
| time | Timestamp of occurrence in UTC |
| hostname, process | Text origin names |
| pid, tid | Integer process and thread IDs |
| severity | Severity |
| tag, message, format | Text label, payload and attachment format |
| blob | Binary attachment |
| utc_offset | Nullable Integer source minutes east of UTC |
| local_time | Nullable Timestamp with the source projection context |

The first 18 fields describe stored data. The last is derived. Only the last
two are nullable on a present event. Programs and searches deliver ingestion IDs paired with original UTC nanoseconds.
Load event text, attachment size and format with get_events. Request
attachment contents separately. Physical utc_ns and database-local
ingestion_id are outside the language.

## Evaluation

LET names are immutable throughout a program. Forward references work.
Cycles and unused invalid declarations fail analysis. LET has no implicit
event, but can select events via braces. Nested predicates and sort keys
see their own event. The main predicate must provide a mandatory lower
bound on time, for example `time >= $NOW - 24h`. A constant Date bound on
time or time.date is allowed. A recurring clock test, a source-local filter,
an event-dependent value or a bound hidden in one OR arm cannot suffice.
All selections share the main time scope and ingestion horizon. Additional
main conditions do not implicitly filter the nested rows.

A collection projects with `$errors.pid`. Use `$errors.(hostname,pid)`
or `{}.(hostname,pid)` for aligned pairs. Separate anonymous queries
have separate identities. Lifted operations combine fields of one source
and scalar values, rejecting unrelated collections. Order defaults to
ascending ingestion ID. Explicit nested keys sort in the given directions,
then by ascending ingestion ID. LIMIT applies after ordering. Main delivery
direction comes from the request.

List elements need a common type, with numeric widening and recursive
tuple compatibility. Tuples preserve order and arity. Membership compares
the whole probe against each candidate. SQL three-valued logic applies.
Only TRUE selects a row. A present tuple containing NULL differs from an
absent tuple. An empty sequence has zero positions. COUNT includes NULL
positions. SINGLE counts positions and requires exactly one. FIRST, LAST
and SINGLE return NULL on absence. Numeric aggregates ignore NULL values
and return NULL when no value contributes.

Time and timestamp parameters represent absolute nanoseconds. The fixed
execution offset defaults to zero, allowed range −1439…1439 minutes.
For `time.date` and `time.tod` it applies to every page. For
`local_time.date` and `local_time.tod` each event supplies its original
minutes. Missing minutes propagate NULL. Timestamp-to-timestamp comparisons
and elapsed arithmetic always use the UTC value. Date or TimeOfDay on either
side projects the timestamp to that component. Each chain edge decides
independently. Date and TimeOfDay cannot compare directly. See
[calendar rules](weaveql-temporal-semantics.md) and [source clock](source-offsets.md).

## Opcode and function reference

The following tables enumerate the IR operations. Each listed function
name is a case-insensitive functionName in the grammar. Optional arguments
use square brackets in signatures. Scalar signatures lift over aligned
collections. N denotes Integer or Real, T a compatible element type and
S a list or event-derived collection.

| Syntax | Opcode | Inputs and result |
| --- | --- | --- |
| binary +, −, * | add, subtract, multiply | N and N to common N |
| /, % | divide, modulo | N / N to Real, Integer % Integer to Integer |
| prefix +, − | positive, negate | numeric or Duration sign |
| &, \|, ^, ~, <<, >> | bit_and, bit_or, bit_xor, bit_not, shift_left, shift_right | Integer operands to Integer |
| =, != or <>, <, <=, >, >= | equal, not_equal, less, less_equal, greater, greater_equal | compatible scalar or tuple operands to Boolean |
| AND, OR, NOT | logical_and, logical_or, logical_not | Boolean logic |
| IS NULL, IS NOT NULL | is_null, is_not_null | any type to non-null Boolean |
| IN, NOT IN | in, not_in | T and compatible S to Boolean |
| [a,b], (a,b) | list, tuple | sequence or ordered components |
| .date, .tod | extract_date, extract_tod | Timestamp to Date or TimeOfDay |
| \|\|, CONCAT(text,text,…) | concat | Text |
| CONTAINS, STARTS WITH, ENDS WITH, LIKE | contains, starts_with, ends_with, like | (Text,Text) to Boolean, also callable by opcode name |
| LOWER, UPPER, TRIM | lower, upper, trim | (Text) to Text |
| SUBSTRING | substring | (Text, Integer start [, Integer length]) to Text, one-based |
| LENGTH | length | (Text, Binary or List) to Integer characters, bytes or positions |
| ABS, FLOOR, CEIL | abs, floor, ceil | (N) to N |
| ROUND | round | (N [, Integer precision]) to N |
| SQRT, POWER | sqrt, power | (N), (N,N) to Real |
| COUNT, EXISTS | count, exists | (S) to Integer count or Boolean nonemptiness |
| SUM, AVG | sum, avg | numeric S to nullable N or Real respectively |
| MIN, MAX | min, max | comparable S to nullable T |
| FIRST, LAST, SINGLE | first, last, single | (S) to nullable T including events |

Bindings, field access, literals, subqueries, ordering and comparison chains
are structural IR nodes. A negative text operator wraps the positive
comparison in logical_not. There is no separate NOCASE opcode. Each
comparison carries its own flag. SQL helpers such as lw_tod, lw_like and
lw_xor are backend internals.

Timestamp plus Duration in either order gives Timestamp. Timestamp minus
Duration gives Timestamp and subtracting timestamps gives Duration.
Two durations add or subtract to Duration. Multiplication by an Integer in
either order returns Duration. Dividing two durations gives Real.
Integer comparisons preserve exact values even when a Real is present.
Bit operations use signed 64-bit two's complement, discard high bits
on left shift and extend the sign on right shift. Shift counts outside
0–63 yield NULL. Numeric types other than Integer are rejected for bits.
See [operator types](../openspec/specs/weaveql-operations/spec.md)
and [SQLite behavior](weaveql-sql-generation.md) for arithmetic details.

## Text comparison

Default equality, ordering, membership and matching are case-sensitive.
LIKE uses % for any sequence and _ for one UTF-8 character. Neither has
special meaning to CONTAINS, STARTS WITH or ENDS WITH. NOT before one
of these infix matches negates it and preserves NULL. NOCASE applies only
to the immediately preceding comparison, including text leaves in tuples
and compatible membership. Each ordered chain edge must contain text.
Stock SQLite lower() folds ASCII letters. É and é remain distinct.
There is no locale selection or full Unicode folding. The custom LIKE,
LENGTH and SUBSTRING helpers process UTF-8 using explicit byte lengths.

## Internal C++ interface

Include [text.hpp](../src/query/text.hpp). The entry points live in
`logweaver::impl::query`. Inputs are temporary string views. Tokens own
spelling and values. Parsed and analyzed results own their data.

~~~cpp
ParameterDeclarations declarations{
    {"period", {ScalarType::duration}}, {"host", {ScalarType::text}},
    {"level", {ScalarType::severity}}
};
ParameterValues data{
    {"period", Value{Duration{3'600'000'000'000LL}}},
    {"host", Value{"server01"}}, {"level", Value{Severity::error}}
};
auto source = "time >= $NOW - $period AND hostname = $host AND severity >= $level";
auto program = parse_program(source);
auto plan = SemanticAnalyzer::analyze(program, declarations);
auto values = bind_parameters(plan, data);
SQLiteQueryExecutor reader(database_path);
InitialRequest request{100, Direction::ascending, 60, values};
auto chunk = reader.execute(plan, request);
std::vector<IngestionId> ids;
for (auto entry : chunk.entries)
    ids.push_back(entry.ingestion_id);
auto visible = reader.get_events(ids);
auto search = analyze_navigation(source, "message CONTAINS 'retry' NOCASE", declarations);
auto next = reader.execute(search, HistoryRequest{chunk.start.origin, 1, chunk.last_id()});
~~~

Include [sqliteexecutor.hpp](../src/query/sqliteexecutor.hpp) for the concrete
reader and [sqlitegenerator.hpp](../src/query/sqlitegenerator.hpp) to compile
explicitly. `lex(text)` returns tokens, `parse_expression(text)` builds a
standalone expression, `analyze_text(source, declarations)` combines parsing
and analysis. `SQLiteGenerator{}.generate(plan, clock, delivery)` uses
QueryContext and DeliveryContext with the bound values. For one initial
page use `execute_text(reader, source, {100}, declarations, data)`.
[Continuation requests](weaveql-query-execution.md) reuse the plan and
origin. The caller owns all cursor state.

The only built-in parameter is $NOW, a Timestamp fixed at first execution.
LET, external and built-in names share one ASCII-insensitive namespace.
C++ declarations and values omit the dollar sign. All declarations need
one matching value, including unused declarations. Extra values, repeated
names, collisions, cycles, wrong types and illegal NULL fail before data
retrieval. Declare a nullable Integer as `{ScalarType::integer, true}` and
supply `Value{nullptr}`. Every scalar field type, Boolean, Real, Date and
TimeOfDay are supported. Supply absolute Timestamp values rather than
unresolved local calendar literals. A tuple of supported scalars or nested
tuples can be declared with TupleType. A single outer list can be declared
with list_of. Use literal tuple/list constructors for their data. Composite
parameters are non-null, element scalars may be nullable. Event records,
collections and dynamic expressions cannot be supplied as parameters.

Binding validates and owns the data once. The resulting shared immutable
set accompanies $NOW, the fixed offset and horizon across chunks, retries,
searches and incremental intervals. A new initial request can bind new
data to the same plan. Use the same declaration order with continuations.

## Diagnostics and limits

SyntaxError, SemanticError, GenerationError and ExecutionError carry a typed
code and a message. Syntax errors may describe the expected construct.
Semantic errors may identify a name, binding and opcode. Execution can
preserve a generation cause. SourceSpan uses zero-based UTF-8 byte offsets
[begin,end), with one-based line and Unicode scalar column at begin.
LF advances the line, CRLF advances it once and a tab counts as one column.
EOF can have a zero-length span. Line zero denotes unavailable location,
including programmatic inputs. Search locations refer to the expression
when parsing the search. Spelling remains available for diagnostics.

Per input allow at most 1 MiB, 32,767 tokens plus EOF, 32 simultaneous
expression parses and expression height 64. Analysis also bounds expanded
textual dependency depth to 64 and expanded nodes per expression to 65,536.
External type nesting is bounded at depth 32. SQLite still imposes its
own variable, expression, statement and value limits. A dynamically
selected list cannot occupy a SQLite scalar cell. This yields a structured
unsupported_shape error. No named zones, regular expressions, custom
projections, mutable bindings or nested LET declarations are supported.
