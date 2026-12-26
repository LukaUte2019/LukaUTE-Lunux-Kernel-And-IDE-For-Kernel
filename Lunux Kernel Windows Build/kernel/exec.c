#include "exec.h"
#include "binfmt.h"
#include "lnx.h"
#include "win32.h"
#include "serial.h"
#include "window.h"
#include "framebuffer.h"
#include "desktop.h"

static int output_window = -1;

void exec_set_output_window(int window_id)
{
    output_window = window_id;
}

void exec_output_write(const char *text)
{
    if (!text || !*text)
        return;
    if (output_window >= 0) {
        window_append_text(output_window, text);
        desktop_draw();
    } else {
        framebuffer_console_write(text);
    }
}

static void show_status(int window_id, const char *text)
{
    serial_print("EXEC: ");
    serial_print(text);
    serial_print("\r\n");

    if (window_id >= 0) {
        window_clear_text(window_id);
        window_append_text(window_id, text);
        window_append_text(window_id, "\n");
    }
}

int exec_launch(const char *path, int status_window)
{
    binfmt_info_t info;

    if (binfmt_probe_file(path, &info) != 0) {
        if (info.type == BINFMT_UNKNOWN) {
            show_status(status_window, "This file is not an executable program.");
            return EXEC_NOT_EXECUTABLE;
        }

        if (info.type == BINFMT_IO_ERROR) {
            show_status(status_window,
                        "Cannot read this file. Check the path or USB drive.");
            return -1;
        }

        if (info.type == BINFMT_UNSUPPORTED_ARCH ||
            info.type == BINFMT_UNSUPPORTED_TYPE ||
            info.type == BINFMT_INVALID)
            show_status(status_window, binfmt_description(&info));
        else
            show_status(status_window,
                        "Cannot read executable headers from this file.");
        return -1;
    }

    if (info.type == BINFMT_LNX) {
        show_status(status_window, "Starting LukaUTE LNX application...");
        return lnx_run(path);
    }

    if (info.type == BINFMT_ELF64) {
        if (info.is_dynamic || info.has_interpreter) {
            show_status(status_window,
                        "Linux ELF needs a dynamic linker; static ET_EXEC only is supported now.");
            return -2;
        }
        show_status(status_window,
                    "Starting static Linux ELF in isolated ring-3 process...");
        int result = exec_elf64_launch(path);
        show_status(status_window, result == 0 ?
                    "Linux application exited successfully." :
                    "Linux application failed or returned a non-zero status.");
        return result;
    }

    if (info.type == BINFMT_PE32) {
        if (info.is_dll) {
            show_status(status_window,
                        "32-bit Windows DLL loading is not supported as a standalone launch.");
            return -2;
        }
        if (info.subsystem == 3U)
            show_status(status_window,
                        "Starting PE32 x86 Windows console application...");
        else if (info.subsystem == 2U)
            show_status(status_window,
                        "Starting PE32 x86 Windows GUI application...");
        else {
            show_status(status_window, "Unsupported PE32 Windows subsystem.");
            return -2;
        }
        int result = exec_pe32_launch(path);
        show_status(status_window, result == 0 ?
                    "32-bit Windows application exited successfully." :
                    "32-bit Windows application failed or used an unsupported API.");
        return result;
    }

    if (info.type == BINFMT_PE32_PLUS) {
        if (info.is_dll) {
            show_status(status_window,
                        "Windows DLL loading is not supported as a standalone program.");
            return -2;
        }
        if (info.subsystem == 3U)
            show_status(status_window,
                        "Starting PE32+ x86-64 Windows console application...");
        else if (info.subsystem == 2U)
            show_status(status_window,
                        "Starting PE32+ x86-64 Windows GUI application...");
        else {
            show_status(status_window, "Unsupported PE32+ Windows subsystem.");
            return -2;
        }
        int result = exec_pe64_launch(path);
        show_status(status_window, result == 0 ?
                    "Windows console program exited successfully." :
                    "Windows program failed or used an unsupported API.");
        return result;
    }

    show_status(status_window, binfmt_description(&info));
    return -2;
}
