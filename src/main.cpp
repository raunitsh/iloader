// iloader: the graphical front end (Wayland).

#include "gui/app.h"
#include "net/tls.h"
#include "rt/log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static rt::Status
RenderPages (gui::App * app, rt::StrView directory, f32 scale)
{
    const gui::Page    pages[] = {gui::Page::Install, gui::Page::Apps, gui::Page::Devices, gui::Page::Account, gui::Page::Settings};
    const char * const names[] = {"install", "apps", "devices", "account", "settings"};
    rt::Status         status;
    usize              i;
    rt::String         path;

    status = app->InitHeadless ();
    if (status.Failed ())
    {
        return status;
    }
    for (i = 0; i < 5; i++)
    {
        path   = rt::String::Format ("%.*s/%s.png", (int) directory.size, directory.data, names[i]);
        status = app->RenderPng (pages[i], path.View (), 1000, 680, scale);
        if (status.Failed ())
        {
            return status;
        }
    }
    return rt::Status::Ok ();
}

int
main (int argc, char ** argv)
{
    gui::App *   app;
    rt::Status   status;
    int          i;
    const char * render;
    const char * script;
    const char * open_path;
    f32          scale;

    render    = nullptr;
    script    = nullptr;
    open_path = nullptr;
    scale     = 1.0f;
    for (i = 1; i < argc; i++)
    {
        if (strcmp (argv[i], "-v") == 0)
        {
            rt::SetLogLevel (rt::LogLevel::Debug);
        }
        else if (strcmp (argv[i], "--render") == 0 && i + 1 < argc)
        {
            // Renders every page to DIR/<page>.png without a compositor.
            i++;
            render = argv[i];
        }
        else if (strcmp (argv[i], "--script") == 0 && i + 1 < argc)
        {
            // With --render DIR: replays a UI script headlessly (see App::RunScript).
            i++;
            script = argv[i];
        }
        else if (strcmp (argv[i], "--scale") == 0 && i + 1 < argc)
        {
            i++;
            scale = (f32) atof (argv[i]);
        }
        else if (strcmp (argv[i], "--version") == 0)
        {
            printf ("iloader %s\n", ILOADER_VERSION);
            return 0;
        }
        else if (argv[i][0] != '-')
        {
            open_path = argv[i];
        }
    }
    status = net::CryptoInit ();
    if (status.Failed ())
    {
        fprintf (stderr, "iloader: %s\n", status.error.what);
        return 1;
    }
    app = new gui::App ();
    if (render != nullptr && script != nullptr)
    {
        status = app->InitHeadless ();
        if (!status.Failed ())
        {
            status = app->RunScript (script, render);
        }
        delete app;
        if (status.Failed ())
        {
            fprintf (stderr, "iloader: %s\n", status.error.what);
            return 1;
        }
        return 0;
    }
    if (render != nullptr)
    {
        status = RenderPages (app, render, scale);
        delete app;
        if (status.Failed ())
        {
            fprintf (stderr, "iloader: %s\n", status.error.what);
            return 1;
        }
        return 0;
    }
    status = app->Init ();
    if (status.Failed ())
    {
        fprintf (stderr, "iloader: %s\n", status.error.what);
        delete app;
        return 1;
    }
    if (open_path != nullptr)
    {
        app->ChooseIpa (open_path);
    }
    app->Run ();
    delete app;
    return 0;
}
