#include "rt/file.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

namespace rt
{

Result<Bytes>
ReadFile (StrView path)
{
    String      name;
    Bytes       out;
    i32         fd;
    isize       got;
    u8          buffer[65536];
    struct stat info;

    name = String::From (path);
    fd   = open (name.CStr (), O_RDONLY | O_CLOEXEC);
    if (fd < 0)
    {
        return Result<Bytes>::Fail (SystemError ("open"));
    }
    if (fstat (fd, &info) == 0 && info.st_size > 0)
    {
        out.Reserve ((usize) info.st_size);
    }
    while (true)
    {
        got = read (fd, buffer, sizeof (buffer));
        if (got < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            close (fd);
            return Result<Bytes>::Fail (SystemError ("read"));
        }
        if (got == 0)
        {
            break;
        }
        out.Append (buffer, (usize) got);
    }
    close (fd);
    return Result<Bytes>::Ok (Move (out));
}

static Status
WriteAll (i32 fd, const void * data, usize size)
{
    const u8 * p;
    isize      wrote;

    p = (const u8 *) data;
    while (size > 0)
    {
        wrote = write (fd, p, size);
        if (wrote < 0)
        {
            if (errno == EINTR)
            {
                continue;
            }
            return Status::Fail (SystemError ("write"));
        }
        p += wrote;
        size -= (usize) wrote;
    }
    return Status::Ok ();
}

static Status
WriteViaTemporary (StrView path, const void * data, usize size, u32 mode, bool durable);

Status
WriteFileAtomic (StrView path, const void * data, usize size, u32 mode)
{
    return WriteViaTemporary (path, data, size, mode, true);
}

Status
ReplaceFile (StrView path, const void * data, usize size, u32 mode)
{
    return WriteViaTemporary (path, data, size, mode, false);
}

static Status
WriteViaTemporary (StrView path, const void * data, usize size, u32 mode, bool durable)
{
    String final_name;
    String temp_name;
    i32    fd;
    Status status;

    final_name = String::From (path);
    temp_name  = String::Format ("%s.tmp.%d", final_name.CStr (), (int) getpid ());
    fd         = open (temp_name.CStr (), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, (mode_t) mode);
    if (fd < 0)
    {
        return Status::Fail (SystemError ("open"));
    }
    status = WriteAll (fd, data, size);
    if (!status.Failed () && durable && fsync (fd) != 0)
    {
        status = Status::Fail (SystemError ("fsync"));
    }
    close (fd);
    if (status.Failed ())
    {
        unlink (temp_name.CStr ());
        return status;
    }
    if (rename (temp_name.CStr (), final_name.CStr ()) != 0)
    {
        status = Status::Fail (SystemError ("rename"));
        unlink (temp_name.CStr ());
        return status;
    }
    return Status::Ok ();
}

Status
WriteFile (StrView path, const void * data, usize size)
{
    String name;
    i32    fd;
    Status status;

    name = String::From (path);
    fd   = open (name.CStr (), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0)
    {
        return Status::Fail (SystemError ("open"));
    }
    status = WriteAll (fd, data, size);
    close (fd);
    return status;
}

bool
PathExists (StrView path)
{
    String      name;
    struct stat info;

    name = String::From (path);
    return stat (name.CStr (), &info) == 0;
}

bool
IsDirectory (StrView path)
{
    String      name;
    struct stat info;

    name = String::From (path);
    return stat (name.CStr (), &info) == 0 && S_ISDIR (info.st_mode);
}

Status
MakeDirs (StrView path, u32 mode)
{
    String partial;
    usize  i;

    for (i = 1; i <= path.size; i++)
    {
        if (i < path.size && path.data[i] != '/')
        {
            continue;
        }
        partial = String::From (path.Sub (0, i));
        if (mkdir (partial.CStr (), (mode_t) mode) != 0 && errno != EEXIST)
        {
            return Status::Fail (SystemError ("mkdir"));
        }
    }
    if (!IsDirectory (path))
    {
        return Status::Fail (MakeError (ErrorKind::Io, "path exists but is not a directory"));
    }
    return Status::Ok ();
}

Status
RemovePath (StrView path)
{
    String name;

    name = String::From (path);
    if (remove (name.CStr ()) != 0 && errno != ENOENT)
    {
        return Status::Fail (SystemError ("remove"));
    }
    return Status::Ok ();
}

Status
RemoveTree (StrView path)
{
    Result<Vec<String>> entries;
    String              child;
    Status              status;
    usize               i;
    struct stat         info;
    String              name;

    name = String::From (path);
    if (lstat (name.CStr (), &info) != 0)
    {
        return errno == ENOENT ? Status::Ok () : Status::Fail (SystemError ("lstat"));
    }
    if (S_ISDIR (info.st_mode))
    {
        entries = ListDirectory (path);
        if (entries.Failed ())
        {
            return Status::Fail (entries.error);
        }
        for (i = 0; i < entries.value.Size (); i++)
        {
            child  = JoinPath (path, entries.value[i].View ());
            status = RemoveTree (child.View ());
            if (status.Failed ())
            {
                return status;
            }
        }
    }
    return RemovePath (path);
}

Result<Vec<String>>
ListDirectory (StrView path)
{
    String      name;
    DIR *       dir;
    dirent *    entry;
    Vec<String> names;
    StrView     entry_name;

    name = String::From (path);
    dir  = opendir (name.CStr ());
    if (dir == nullptr)
    {
        return Result<Vec<String>>::Fail (SystemError ("opendir"));
    }
    while (true)
    {
        entry = readdir (dir);
        if (entry == nullptr)
        {
            break;
        }
        entry_name = StrView (entry->d_name);
        if (entry_name.Equals (".") || entry_name.Equals (".."))
        {
            continue;
        }
        names.Push (String::From (entry_name));
    }
    closedir (dir);
    return Result<Vec<String>>::Ok (Move (names));
}

Result<u64>
FileSize (StrView path)
{
    String      name;
    struct stat info;

    name = String::From (path);
    if (stat (name.CStr (), &info) != 0)
    {
        return Result<u64>::Fail (SystemError ("stat"));
    }
    return Result<u64>::Ok ((u64) info.st_size);
}

String
JoinPath (StrView a, StrView b)
{
    String out;

    out = String::From (a);
    if (!a.Empty () && !a.EndsWith ("/") && !b.StartsWith ("/"))
    {
        out.AppendChar ('/');
    }
    out.Append (b);
    return out;
}

StrView
BaseName (StrView path)
{
    usize i;

    while (path.size > 1 && path.data[path.size - 1] == '/')
    {
        path.size--;
    }
    for (i = path.size; i > 0; i--)
    {
        if (path.data[i - 1] == '/')
        {
            return path.Sub (i, path.size - i);
        }
    }
    return path;
}

StrView
DirName (StrView path)
{
    usize i;

    for (i = path.size; i > 0; i--)
    {
        if (path.data[i - 1] == '/')
        {
            return path.Sub (0, i == 1 ? 1 : i - 1);
        }
    }
    return StrView (".");
}

static String
XdgDir (const char * variable, const char * fallback)
{
    const char * value;
    const char * home;

    value = getenv (variable);
    if (value != nullptr && value[0] == '/')
    {
        return JoinPath (value, "iloader");
    }
    home = getenv ("HOME");
    if (home == nullptr)
    {
        home = "/tmp";
    }
    return String::Format ("%s/%s/iloader", home, fallback);
}

String
DataDir ()
{
    return XdgDir ("XDG_DATA_HOME", ".local/share");
}

String
ConfigDir ()
{
    return XdgDir ("XDG_CONFIG_HOME", ".config");
}

String
CacheDir ()
{
    return XdgDir ("XDG_CACHE_HOME", ".cache");
}

Result<String>
MakeTempDir (StrView prefix)
{
    const char * base;
    String       pattern;

    base = getenv ("XDG_RUNTIME_DIR");
    if (base == nullptr || base[0] != '/')
    {
        base = "/tmp";
    }
    pattern = String::Format ("%s/%.*s-XXXXXX", base, (int) prefix.size, prefix.data);
    if (mkdtemp (pattern.data) == nullptr)
    {
        return Result<String>::Fail (SystemError ("mkdtemp"));
    }
    return Result<String>::Ok (Move (pattern));
}

}        // namespace rt
