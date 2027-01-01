// Lint self-test: every line marked EXPECT must produce exactly those diagnostics, and no other
// line may produce any. Checked by tools/lint/tests/selftest.py.

#define DECLARE_COUNTER(name) int name = 0

struct Pair
{
    int first;
    int second;
};

static int
LateDeclaration (int a)
{
    a++;
    int b = a;        // EXPECT: iloader-decls-at-top
    return b;
}

static int
NestedDeclarations (int a)
{
    int total;

    total = 0;
    if (a > 0)
    {
        int doubled = a * 2;        // EXPECT: iloader-decls-at-top
        total += doubled;
    }
    for (int i = 0; i < a; i++)        // EXPECT: iloader-decls-at-top
    {
        total += i;
    }
    if (int copy = a)        // EXPECT: iloader-decls-at-top
    {
        total += copy;
    }
    switch (int tag = a % 3; tag)        // EXPECT: iloader-decls-at-top
    {
        case 0:
            total++;
            break;
        default:
            break;
    }
    return total;
}

static int
RangeFor ()
{
    int values[3];
    int sum;

    values[0] = 1;
    values[1] = 2;
    values[2] = 3;
    sum       = 0;
    for (int value : values)        // EXPECT: iloader-decls-at-top
    {
        sum += value;
    }
    return sum;
}

static auto        // EXPECT: iloader-no-auto
DeducedReturn ()
{
    return 1;
}

static int
AutoVariables (Pair pair)
{
    auto x               = 1;           // EXPECT: iloader-no-auto
    auto [first, second] = pair;        // EXPECT: iloader-no-auto

    return x + first + second;
}

static auto        // EXPECT: iloader-no-auto
TrailingReturn () -> int
{
    return 2;
}

static int
UsesLambda (int a)
{
    int result;

    result = [] (int v) {        // EXPECT: iloader-no-lambda
        return v + 1;
    }(a);
    return result;
}

static int
UsesGoto (int a)
{
    if (a > 0)
    {
        goto done;        // EXPECT: iloader-no-goto
    }
    a = 1;
done:
    return a;
}

static int
MacroDeclaration ()
{
    DECLARE_COUNTER (hidden);        // EXPECT: iloader-no-macro-decls

    return hidden;
}

static int
bad_function_name ()        // EXPECT: readability-identifier-naming
{
    return 0;
}

struct Window
{
    void present ();        // EXPECT: readability-identifier-naming
};

static int *
NullAsZero ()
{
    return 0;        // EXPECT: modernize-use-nullptr
}

int
main ()
{
    Pair pair;

    pair.first  = 1;
    pair.second = 2;
    return LateDeclaration (1) + NestedDeclarations (2) + RangeFor () + DeducedReturn () + AutoVariables (pair) + TrailingReturn () + UsesLambda (3) + UsesGoto (4) + MacroDeclaration () + bad_function_name () + (NullAsZero () == nullptr);
}
