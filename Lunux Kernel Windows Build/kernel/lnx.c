#include <stdint.h>
#include <stddef.h>

#include "lnx.h"
#include "vfs.h"
#include "serial.h"
#include "window.h"
#include "desktop.h"
#include "framebuffer.h"
#include "input.h"
#include "keyboard_ps2.h"
#include "mouse.h"
#include "cursor.h"
#include "xhci.h"
#include "terminal.h"

#define LNX_HEADER_SIZE 16
#define LNX_STACK_SIZE 64
#define LNX_MAX_FILE (LNX_HEADER_SIZE + VFS_MAX_FILE_SIZE)
#define LNX_MAX_STEPS 100000000U

enum {
    LNX_HALT      = 0x00,
    LNX_PRINT     = 0x01,
    LNX_PUSH32    = 0x02,
    LNX_ADD       = 0x03,
    LNX_SUB       = 0x04,
    LNX_MUL       = 0x05,
    LNX_DIV       = 0x06,
    LNX_DUP       = 0x07,
    LNX_DROP      = 0x08,
    LNX_JMP       = 0x09,
    LNX_JZ        = 0x0A,
    LNX_PRINT_U32 = 0x0B,

    LNX_CLEAR     = 0x0C,
    LNX_PIXEL     = 0x0D,
    LNX_RECT      = 0x0E,
    LNX_LINE      = 0x0F,
    LNX_TEXT      = 0x10,
    LNX_BUTTON    = 0x11,
    LNX_ONCLICK   = 0x12,
    LNX_RET       = 0x13,
    LNX_READCHAR  = 0x14,
    LNX_PUTCHAR   = 0x15,
    LNX_SHELL     = 0x16
};

typedef struct {
    uint8_t image[LNX_MAX_FILE];

    const uint8_t *code;
    uint32_t code_size;

    int window_id;
    int is_active;
    int is_callback_running;

    uint32_t callback_addresses[256];
    uint8_t callback_enabled[256];
} LnxApp;

#define LNX_MAX_APPS MAX_WINDOWS

static LnxApp apps[LNX_MAX_APPS];
static LnxApp *current_app;
static int apps_initialized;

/*
 * Keep the existing VM implementation readable.
 * These names now refer to the currently selected application.
 */
#define program_image   (current_app->image)
#define active_code     (current_app->code)
#define active_code_size (current_app->code_size)
#define app_window      (current_app->window_id)
#define app_active      (current_app->is_active)
#define callback_running (current_app->is_callback_running)
#define callback_pc     (current_app->callback_addresses)
#define callback_valid  (current_app->callback_enabled)

static uint16_t read_u16(const uint8_t *p) {
    return (uint16_t)p[0] |
           ((uint16_t)p[1] << 8);
}

static uint32_t read_u32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static int have_bytes(uint32_t pc, uint32_t count) {
    return pc <= active_code_size &&
           count <= active_code_size - pc;
}

static void output_text(const char *text) {
    if (!text)
        return;

    /* Serial output is retained for debugging. */
    serial_print(text);

    if (app_window >= 0) {
        window_append_text(app_window, text);
        /* PRINT often precedes a blocking READCHAR. Redraw immediately so
           prompts and startup text are visible before waiting for a key. */
        desktop_draw();
    }
}

static void print_u32(uint32_t value) {
    char text[11];
    int pos = 10;

    text[pos] = '\0';

    do {
        text[--pos] = '0' + (value % 10);
        value /= 10;
    } while (value && pos > 0);

    output_text(&text[pos]);
}

static int lnx_error(const char *message) {
    output_text("LNX error: ");
    output_text(message);
    output_text("\n");
    return -1;
}


/*
 * LNX instruction-boundary validation.
 *
 * Every executable instruction is marked before execution.
 * Branches and callbacks must point to marked instruction starts.
 */
static uint8_t instruction_start[VFS_MAX_FILE_SIZE];
static uint16_t instruction_next[VFS_MAX_FILE_SIZE];

static int validate_code(uint32_t entry) {
    for (uint32_t i = 0; i < VFS_MAX_FILE_SIZE; i++) {
        instruction_start[i] = 0;
        instruction_next[i] = 0;
    }

    uint32_t pc = 0;

    /* Pass 1: decode every instruction and mark its starting offset. */
    while (pc < active_code_size) {
        uint32_t start = pc;

        instruction_start[start] = 1;

        uint8_t opcode = active_code[pc++];

        switch (opcode) {
            case LNX_HALT:
            case LNX_RET:
            case LNX_ADD:
            case LNX_SUB:
            case LNX_MUL:
            case LNX_DIV:
            case LNX_DUP:
            case LNX_DROP:
            case LNX_PRINT_U32:
            case LNX_READCHAR:
            case LNX_PUTCHAR:
            case LNX_SHELL:
                break;

            case LNX_PUSH32:
            case LNX_JMP:
            case LNX_JZ:
            case LNX_CLEAR:
                if (!have_bytes(pc, 4))
                    return lnx_error("truncated instruction");

                pc += 4;
                break;

            case LNX_PRINT: {
                if (!have_bytes(pc, 2))
                    return lnx_error("truncated PRINT");

                uint16_t length = read_u16(&active_code[pc]);
                pc += 2;

                if (length >= 512 || !have_bytes(pc, length))
                    return lnx_error("invalid PRINT length");

                pc += length;
                break;
            }

            case LNX_PIXEL:
                if (!have_bytes(pc, 12))
                    return lnx_error("truncated PIXEL");

                pc += 12;
                break;

            case LNX_RECT:
            case LNX_LINE:
                if (!have_bytes(pc, 20))
                    return lnx_error("truncated graphics instruction");

                pc += 20;
                break;

            case LNX_TEXT: {
                if (!have_bytes(pc, 14))
                    return lnx_error("truncated TEXT");

                uint16_t length = read_u16(&active_code[pc + 12]);

                if (length >= 64)
                    return lnx_error("invalid TEXT length");

                pc += 14;

                if (!have_bytes(pc, length))
                    return lnx_error("truncated TEXT string");

                pc += length;
                break;
            }

            case LNX_BUTTON: {
                if (!have_bytes(pc, 26))
                    return lnx_error("truncated BUTTON");

                uint32_t id = read_u32(&active_code[pc + 16]);
                uint16_t length = read_u16(&active_code[pc + 24]);

                if (id > 255 || length >= 32)
                    return lnx_error("invalid BUTTON");

                pc += 26;

                if (!have_bytes(pc, length))
                    return lnx_error("truncated BUTTON label");

                pc += length;
                break;
            }

            case LNX_ONCLICK: {
                if (!have_bytes(pc, 8))
                    return lnx_error("truncated ONCLICK");

                uint32_t id = read_u32(&active_code[pc]);

                if (id > 255)
                    return lnx_error("invalid callback ID");

                pc += 8;
                break;
            }

            default:
                return lnx_error("unknown opcode during validation");
        }

        instruction_next[start] = (uint16_t)pc;
    }

    /* The entry point must be an actual instruction. */
    if (entry >= active_code_size || !instruction_start[entry])
        return lnx_error("entry point is not an instruction");

    /*
     * Pass 2: verify all control-flow destinations.
     */
    pc = 0;

    while (pc < active_code_size) {
        uint8_t opcode = active_code[pc];

        if (opcode == LNX_JMP || opcode == LNX_JZ) {
            uint32_t target = read_u32(&active_code[pc + 1]);

            if (target >= active_code_size ||
                !instruction_start[target])
                return lnx_error("jump target is not an instruction");
        }

        if (opcode == LNX_ONCLICK) {
            uint32_t target = read_u32(&active_code[pc + 5]);

            if (target >= active_code_size ||
                !instruction_start[target])
                return lnx_error("callback target is not an instruction");
        }

        uint32_t next = instruction_next[pc];

        if (next <= pc || next > active_code_size)
            return lnx_error("invalid instruction layout");

        pc = next;
    }

    return 0;
}

static int execute_code(uint32_t start_pc, int is_callback);

/* READCHAR is a blocking VM operation, so it services both keyboard buses
   and xHCI while waiting instead of relying on the outer desktop loop. */
static int wait_for_terminal_character(void)
{
    for (;;) {
        int ch = input_keyboard_getchar();
        if (ch >= 0)
            return ch;
        if (!app_active)
            return -1;

        xhci_poll();
        keyboard_ps2_poll();
        mouse_ps2_poll();
        cursor_keyboard_poll();
        __asm__ volatile ("pause");
    }
}

static void lnx_window_closed(int window_id)
{
    for (int i = 0; i < LNX_MAX_APPS; i++) {
        LnxApp *app = &apps[i];

        if (!app->is_active || app->window_id != window_id)
            continue;

        app->is_active = 0;
        app->window_id = -1;
        app->is_callback_running = 0;

        for (int b = 0; b < 256; b++)
            app->callback_enabled[b] = 0;

        serial_print("LNX: application window closed\\r\\n");
        return;
    }
}

static void lnx_button_clicked(int window_id, int button_id) {
    for (int i = 0; i < LNX_MAX_APPS; i++) {
        LnxApp *app = &apps[i];

        if (!app->is_active || app->window_id != window_id)
            continue;

        if (button_id < 0 || button_id > 255)
            return;

        if (app->is_callback_running || !app->callback_enabled[button_id])
            return;

        LnxApp *previous_app = current_app;
        current_app = app;

        app->is_callback_running = 1;
        serial_print("LNX: button callback started\\r\\n");

        execute_code(app->callback_addresses[button_id], 1);

        app->is_callback_running = 0;

        if (app->is_active)
            desktop_draw();

        current_app = previous_app;
        return;
    }
}

static int execute_code(uint32_t start_pc, int is_callback) {
    int32_t stack[LNX_STACK_SIZE];
    size_t sp = 0;
    uint32_t pc = start_pc;

    if (pc >= active_code_size)
        return lnx_error("invalid entry point");

    for (uint32_t steps = 0; steps < LNX_MAX_STEPS; steps++) {
        if (!have_bytes(pc, 1))
            return lnx_error("instruction outside program");

        uint8_t opcode = active_code[pc++];

        switch (opcode) {
            case LNX_HALT:
                return 0;

            case LNX_RET:
                if (!is_callback)
                    return lnx_error("RET outside callback");
                return 0;

            case LNX_PRINT: {
                if (!have_bytes(pc, 2))
                    return lnx_error("invalid PRINT");

                uint16_t length = read_u16(&active_code[pc]);
                pc += 2;

                if (length >= 512 || !have_bytes(pc, length))
                    return lnx_error("invalid PRINT string");

                char text[512];

                for (uint16_t i = 0; i < length; i++)
                    text[i] = (char)active_code[pc + i];

                text[length] = '\0';
                output_text(text);
                pc += length;
                break;
            }

            case LNX_PUSH32: {
                if (!have_bytes(pc, 4))
                    return lnx_error("invalid PUSH");

                if (sp >= LNX_STACK_SIZE)
                    return lnx_error("stack overflow");

                stack[sp++] = (int32_t)read_u32(&active_code[pc]);
                pc += 4;
                break;
            }

            case LNX_ADD:
            case LNX_SUB:
            case LNX_MUL:
            case LNX_DIV: {
                if (sp < 2)
                    return lnx_error("stack underflow");

                int32_t b = stack[--sp];
                int32_t a = stack[--sp];
                int32_t result;

                if (opcode == LNX_ADD)
                    result = (int32_t)((uint32_t)a + (uint32_t)b);
                else if (opcode == LNX_SUB)
                    result = (int32_t)((uint32_t)a - (uint32_t)b);
                else if (opcode == LNX_MUL)
                    result = (int32_t)((uint32_t)a * (uint32_t)b);
                else {
                    if (b == 0)
                        return lnx_error("division by zero");

                    if (a == (-2147483647 - 1) && b == -1)
                        result = a;
                    else
                        result = a / b;
                }

                stack[sp++] = result;
                break;
            }

            case LNX_DUP:
                if (sp == 0 || sp >= LNX_STACK_SIZE)
                    return lnx_error("invalid DUP");

                stack[sp] = stack[sp - 1];
                sp++;
                break;

            case LNX_DROP:
                if (sp == 0)
                    return lnx_error("stack underflow");

                sp--;
                break;

            case LNX_PRINT_U32:
                if (sp == 0)
                    return lnx_error("stack underflow");

                print_u32((uint32_t)stack[--sp]);
                break;

            case LNX_READCHAR: {
                if (sp >= LNX_STACK_SIZE)
                    return lnx_error("stack overflow");
                int ch = wait_for_terminal_character();
                if (ch < 0)
                    return 0; /* The terminal window was closed. */
                stack[sp++] = ch;
                break;
            }

            case LNX_SHELL:
                terminal_shell_run(app_window, &current_app->is_active);
                break;

            case LNX_PUTCHAR: {
                if (sp == 0)
                    return lnx_error("stack underflow");
                char text[2];
                text[0] = (char)stack[--sp];
                text[1] = '\0';
                output_text(text);
                break;
            }

            case LNX_JMP:
            case LNX_JZ: {
                if (!have_bytes(pc, 4))
                    return lnx_error("invalid jump");

                uint32_t target = read_u32(&active_code[pc]);
                pc += 4;

                if (target >= active_code_size)
                    return lnx_error("jump outside program");

                if (opcode == LNX_JMP) {
                    pc = target;
                } else {
                    if (sp == 0)
                        return lnx_error("stack underflow");

                    if (stack[--sp] == 0)
                        pc = target;
                }
                break;
            }

            /* CLEAR color */
            case LNX_CLEAR: {
                if (!have_bytes(pc, 4))
                    return lnx_error("invalid CLEAR");

                uint32_t color = read_u32(&active_code[pc]);
                pc += 4;

                window_canvas_clear(app_window, color);
                break;
            }

            /* PIXEL x y color */
            case LNX_PIXEL: {
                if (!have_bytes(pc, 12))
                    return lnx_error("invalid PIXEL");

                int32_t x = (int32_t)read_u32(&active_code[pc]);
                int32_t y = (int32_t)read_u32(&active_code[pc + 4]);
                uint32_t color = read_u32(&active_code[pc + 8]);

                pc += 12;

                window_canvas_pixel(app_window, x, y, color);
                break;
            }

            /* RECT x y width height color */
            case LNX_RECT: {
                if (!have_bytes(pc, 20))
                    return lnx_error("invalid RECT");

                int32_t x = (int32_t)read_u32(&active_code[pc]);
                int32_t y = (int32_t)read_u32(&active_code[pc + 4]);
                int32_t w = (int32_t)read_u32(&active_code[pc + 8]);
                int32_t h = (int32_t)read_u32(&active_code[pc + 12]);
                uint32_t color = read_u32(&active_code[pc + 16]);

                pc += 20;

                window_canvas_rect(app_window, x, y, w, h, color);
                break;
            }

            /* LINE x1 y1 x2 y2 color */
            case LNX_LINE: {
                if (!have_bytes(pc, 20))
                    return lnx_error("invalid LINE");

                int32_t x1 = (int32_t)read_u32(&active_code[pc]);
                int32_t y1 = (int32_t)read_u32(&active_code[pc + 4]);
                int32_t x2 = (int32_t)read_u32(&active_code[pc + 8]);
                int32_t y2 = (int32_t)read_u32(&active_code[pc + 12]);
                uint32_t color = read_u32(&active_code[pc + 16]);

                pc += 20;

                window_canvas_line(app_window, x1, y1, x2, y2, color);
                break;
            }

            /* TEXT x y color length string */
            case LNX_TEXT: {
                if (!have_bytes(pc, 14))
                    return lnx_error("invalid TEXT");

                int32_t x = (int32_t)read_u32(&active_code[pc]);
                int32_t y = (int32_t)read_u32(&active_code[pc + 4]);
                uint32_t color = read_u32(&active_code[pc + 8]);
                uint16_t length = read_u16(&active_code[pc + 12]);

                pc += 14;

                if (length >= 64 || !have_bytes(pc, length))
                    return lnx_error("invalid TEXT string");

                char text[64];

                for (uint16_t i = 0; i < length; i++)
                    text[i] = (char)active_code[pc + i];

                text[length] = '\0';
                pc += length;

                window_canvas_text(app_window, x, y, color, text);
                break;
            }

            /* BUTTON x y w h id color length label */
            case LNX_BUTTON: {
                if (!have_bytes(pc, 26))
                    return lnx_error("invalid BUTTON");

                int32_t x = (int32_t)read_u32(&active_code[pc]);
                int32_t y = (int32_t)read_u32(&active_code[pc + 4]);
                int32_t w = (int32_t)read_u32(&active_code[pc + 8]);
                int32_t h = (int32_t)read_u32(&active_code[pc + 12]);
                uint32_t id = read_u32(&active_code[pc + 16]);
                uint32_t color = read_u32(&active_code[pc + 20]);
                uint16_t length = read_u16(&active_code[pc + 24]);

                pc += 26;

                if (id > 255 || length >= 32 ||
                    !have_bytes(pc, length))
                    return lnx_error("invalid BUTTON label or ID");

                char label[32];

                for (uint16_t i = 0; i < length; i++)
                    label[i] = (char)active_code[pc + i];

                label[length] = '\0';
                pc += length;

                if (window_add_button(
                        app_window, x, y, w, h,
                        (int)id, color, label) != 0)
                    return lnx_error("could not create button");

                break;
            }

            /* ONCLICK button_id code_address */
            case LNX_ONCLICK: {
                if (!have_bytes(pc, 8))
                    return lnx_error("invalid ONCLICK");

                uint32_t id = read_u32(&active_code[pc]);
                uint32_t target = read_u32(&active_code[pc + 4]);

                pc += 8;

                if (id > 255 || target >= active_code_size)
                    return lnx_error("invalid callback");

                callback_pc[id] = target;
                callback_valid[id] = 1;
                break;
            }

            default:
                return lnx_error("unknown opcode");
        }
    }

    return lnx_error("instruction limit reached");
}

int lnx_run(const char *path) {
    if (!path)
        return -1;

    /*
     * Initialize window IDs once. Static storage starts at zero,
     * but -1 means that an application slot has no window.
     */
    if (!apps_initialized) {
        for (int i = 0; i < LNX_MAX_APPS; i++) {
            apps[i].window_id = -1;
            apps[i].is_active = 0;
            apps[i].is_callback_running = 0;
        }
        apps_initialized = 1;
    }

    LnxApp *previous_app = current_app;
    int slot = -1;

    for (int i = 0; i < LNX_MAX_APPS; i++) {
        if (!apps[i].is_active && apps[i].window_id < 0) {
            slot = i;
            break;
        }
    }

    if (slot < 0) {
        serial_print("LNX error: no free application slots\\r\\n");
        return -1;
    }

    current_app = &apps[slot];

    app_window = -1;
    app_active = 0;
    callback_running = 0;

    for (int i = 0; i < 256; i++)
        callback_valid[i] = 0;

    size_t file_size = 0;

    if (vfs_read_file(
            path,
            program_image,
            sizeof(program_image),
            &file_size
        ) != 0) {
        int error = lnx_error("file not found");
        current_app = previous_app;
        return error;
    }

    if (file_size < LNX_HEADER_SIZE) {
        int error = lnx_error("file too small");
        current_app = previous_app;
        return error;
    }

    if (program_image[0] != 'L' ||
        program_image[1] != 'N' ||
        program_image[2] != 'X' ||
        program_image[3] != '1') {
        int error = lnx_error("invalid LNX signature");
        current_app = previous_app;
        return error;
    }

    if (program_image[4] != 1 ||
        program_image[5] != LNX_HEADER_SIZE ||
        read_u16(&program_image[6]) != 0) {
        int error = lnx_error("unsupported LNX header");
        current_app = previous_app;
        return error;
    }

    uint32_t code_size = read_u32(&program_image[8]);
    uint32_t entry = read_u32(&program_image[12]);

    if (code_size == 0 ||
        code_size > file_size - LNX_HEADER_SIZE ||
        entry >= code_size) {
        int error = lnx_error("invalid program size or entry");
        current_app = previous_app;
        return error;
    }

    active_code = &program_image[LNX_HEADER_SIZE];
    active_code_size = code_size;

    if (validate_code(entry) != 0) {
        current_app = previous_app;
        return -1;
    }

    /* Hide the framebuffer boot log, but keep COM1 serial output. */
    framebuffer_console_set_visible(0);

    int screen_w = (int)framebuffer_width();
    int screen_h = (int)framebuffer_height();

    int window_w = screen_w > 680 ? 640 : screen_w - 20;
    int window_h = screen_h > 500 ? 440 : screen_h - 40;

    if (window_w < 180 || window_h < 140) {
        int error = lnx_error("screen is too small");
        current_app = previous_app;
        return error;
    }

    int window_x = (screen_w - window_w) / 2;
    int window_y = (screen_h - window_h) / 2;

    int is_terminal = 0;
    const char *terminal_path = "/bin/terminal.lnx";
    size_t path_i = 0;
    while (path[path_i] && terminal_path[path_i] &&
           path[path_i] == terminal_path[path_i])
        path_i++;
    is_terminal = path[path_i] == '\0' && terminal_path[path_i] == '\0';

    app_window = window_create(
        is_terminal ? "LukaUTE Terminal" : "LNX GRAPHICS PROGRAM",
        window_x, window_y,
        window_w, window_h
    );

    if (app_window < 0) {
        int error = lnx_error("could not create application window");
        current_app = previous_app;
        return error;
    }

    if (is_terminal)
        window_set_terminal_mode(app_window, 1);

    app_active = 1;

    window_set_button_handler_for_window(
        app_window, lnx_button_clicked);

    window_set_close_handler_for_window(
        app_window, lnx_window_closed);

    /* Present the new window before running bytecode. In particular, the
       terminal's first READCHAR may block indefinitely. */
    desktop_draw();
    if (!is_terminal)
        output_text("LNX graphics program started\n");

    int result = execute_code(entry, 0);

    if (result == 0)
        output_text("Program finished. Click a button.\\n");

    desktop_draw();

    current_app = previous_app;
    return result;
}
