// Lint self-test: compliant code. No diagnostic may fire anywhere in this file.
// Mentioning auto in a comment is fine, as is the string "auto" and names like automatic.

#define MAKE_FLAG(bit) (1u << (bit))

template <typename T>
struct Box
{
    T value;

    Box () :
        value ()
    {
    }

    T
    Get () const
    {
        T copy = value;

        return copy;
    }
};

struct ValueLess
{
    static bool
    Less (const int & a, const int & b)
    {
        return a < b;
    }
};

static const char * const Label = "auto";

static int
LoopsAndBlocks (int count)
{
    int          i;
    int          automatic;
    unsigned int flags;
    Box<int>     box;

    automatic = 0;
    flags     = MAKE_FLAG (3);
    for (i = 0; i < count; i++)
    {
        if (ValueLess::Less (i, 5))
        {
            automatic += i;
        }
    }
    switch (count)
    {
        case 0:
        {
            automatic = -1;
            break;
        }
        default:
            break;
    }
    return automatic + box.Get () + (int) flags + (Label[0] == 'a');
}

static int
LocalTypes ()
{
    struct Local
    {
        int
        Twice (int v) const
        {
            int result;

            result = v * 2;
            return result;
        }
    };
    Local local;

    static_assert (sizeof (int) >= 4, "int is at least 32 bits");
    return local.Twice (3);
}

int
main ()
{
    return LoopsAndBlocks (10) + LocalTypes ();
}
