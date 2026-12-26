#include "input.h"

#define INPUT_EVENT_CAPACITY 256U
#define INPUT_EVENT_MASK (INPUT_EVENT_CAPACITY - 1U)
#define INPUT_KEY_MAX 768U
#define INPUT_CHAR_CAPACITY 128U
#define INPUT_CHAR_MASK (INPUT_CHAR_CAPACITY - 1U)

/*
 * The shape follows Linux's input core: drivers submit normalized events,
 * and consumers dequeue them independently of the USB transport.
 * LukaUTE is currently single-core and polled, so no lock is needed here.
 */
static input_event_t event_queue[INPUT_EVENT_CAPACITY];
static volatile uint32_t event_head;
static volatile uint32_t event_tail;
static uint8_t key_state[INPUT_KEY_MAX];
static uint8_t previous_keys[6];
static uint8_t caps_lock;

static char character_queue[INPUT_CHAR_CAPACITY];
static volatile uint32_t character_head;
static volatile uint32_t character_tail;
static int32_t keyboard_pointer_dx;
static int32_t keyboard_pointer_dy;
static bool keyboard_pointer_click_pending;
static uint8_t usb_arrow_repeat[4];

static void queue_event(uint16_t type, uint16_t code, int32_t value)
{
    uint32_t next = (event_head + 1U) & INPUT_EVENT_MASK;
    if (next == event_tail)
        event_tail = (event_tail + 1U) & INPUT_EVENT_MASK;

    event_queue[event_head].type = type;
    event_queue[event_head].code = code;
    event_queue[event_head].value = value;
    __asm__ volatile ("" ::: "memory");
    event_head = next;
}

static void queue_character(char ch)
{
    uint32_t next = (character_head + 1U) & INPUT_CHAR_MASK;
    if (next == character_tail)
        character_tail = (character_tail + 1U) & INPUT_CHAR_MASK;
    character_queue[character_head] = ch;
    __asm__ volatile ("" ::: "memory");
    character_head = next;
}

void input_init(void)
{
    event_head = event_tail = 0;
    character_head = character_tail = 0;
    caps_lock = 0;
    keyboard_pointer_dx = 0;
    keyboard_pointer_dy = 0;
    keyboard_pointer_click_pending = false;
    for (uint32_t i = 0; i < 4U; ++i)
        usb_arrow_repeat[i] = 0;
    for (uint32_t i = 0; i < INPUT_KEY_MAX; i++)
        key_state[i] = 0;
    for (uint32_t i = 0; i < 6U; i++)
        previous_keys[i] = 0;
}

bool input_read_event(input_event_t *event)
{
    if (!event || event_tail == event_head)
        return false;
    __asm__ volatile ("" ::: "memory");
    *event = event_queue[event_tail];
    event_tail = (event_tail + 1U) & INPUT_EVENT_MASK;
    return true;
}

bool input_key_down(uint16_t keycode)
{
    return keycode < INPUT_KEY_MAX && key_state[keycode] != 0;
}

void input_report_key(uint16_t keycode, int value)
{
    if (keycode >= INPUT_KEY_MAX)
        return;
    if (value == 2) {
        if (key_state[keycode])
            queue_event(INPUT_EV_KEY, keycode, 2);
        return;
    }
    uint8_t down = value ? 1U : 0U;
    if (key_state[keycode] == down)
        return;
    key_state[keycode] = down;
    queue_event(INPUT_EV_KEY, keycode, down);
}

void input_report_rel(uint16_t code, int32_t value)
{
    if (value)
        queue_event(INPUT_EV_REL, code, value);
}

void input_sync(void)
{
    queue_event(INPUT_EV_SYN, INPUT_SYN_REPORT, 0);
}

/* USB HID keyboard usage -> Linux-compatible input key code. */
static uint16_t hid_usage_to_keycode(uint8_t usage)
{
    static const uint8_t letter_codes[26] = {
        30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50,
        49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44
    };
    static const uint8_t digit_codes[10] = {
        2, 3, 4, 5, 6, 7, 8, 9, 10, 11
    };

    if (usage >= 0x04U && usage <= 0x1DU)
        return letter_codes[usage - 0x04U];
    if (usage >= 0x1EU && usage <= 0x26U)
        return digit_codes[usage - 0x1EU];
    if (usage == 0x27U)
        return 11; /* 0 */

    switch (usage) {
    case 0x28: return 28;  /* Enter */
    case 0x29: return 1;   /* Escape */
    case 0x2A: return 14;  /* Backspace */
    case 0x2B: return 15;  /* Tab */
    case 0x2C: return 57;  /* Space */
    case 0x2D: return 12;  /* - */
    case 0x2E: return 13;  /* = */
    case 0x2F: return 26;  /* [ */
    case 0x30: return 27;  /* ] */
    case 0x31: return 43;  /* backslash */
    case 0x33: return 39;  /* ; */
    case 0x34: return 40;  /* ' */
    case 0x35: return 41;  /* ` */
    case 0x36: return 51;  /* , */
    case 0x37: return 52;  /* . */
    case 0x38: return 53;  /* / */
    case 0x39: return 58;  /* Caps Lock */
    case 0x3A: return 59;
    case 0x3B: return 60;
    case 0x3C: return 61;
    case 0x3D: return 62;
    case 0x3E: return 63;
    case 0x3F: return 64;
    case 0x40: return 65;
    case 0x41: return 66;
    case 0x42: return 67;
    case 0x43: return 68;
    case 0x44: return 87;
    case 0x45: return 88;
    case 0x49: return 110; /* Insert */
    case 0x4A: return 102; /* Home */
    case 0x4B: return 104; /* Page Up */
    case 0x4C: return 111; /* Delete */
    case 0x4D: return 107; /* End */
    case 0x4E: return 109; /* Page Down */
    case 0x4F: return 106; /* Right */
    case 0x50: return 105; /* Left */
    case 0x51: return 108; /* Down */
    case 0x52: return 103; /* Up */
    case 0xE0: return 29;  /* Left Ctrl */
    case 0xE1: return 42;  /* Left Shift */
    case 0xE2: return 56;  /* Left Alt */
    case 0xE3: return 125; /* Left GUI */
    case 0xE4: return 97;  /* Right Ctrl */
    case 0xE5: return 54;  /* Right Shift */
    case 0xE6: return 100; /* Right Alt */
    case 0xE7: return 126; /* Right GUI */
    default: return 0;
    }
}

static char keycode_to_ascii(uint16_t keycode)
{
    static const char normal_digits[] = "1234567890";
    static const char shifted_digits[] = "!@#$%^&*()";
    static const struct { uint16_t code; char value; } letters[] = {
        {16,'q'}, {17,'w'}, {18,'e'}, {19,'r'}, {20,'t'}, {21,'y'},
        {22,'u'}, {23,'i'}, {24,'o'}, {25,'p'}, {30,'a'}, {31,'s'},
        {32,'d'}, {33,'f'}, {34,'g'}, {35,'h'}, {36,'j'}, {37,'k'},
        {38,'l'}, {44,'z'}, {45,'x'}, {46,'c'}, {47,'v'}, {48,'b'},
        {49,'n'}, {50,'m'}
    };
    bool shifted = input_key_down(42) || input_key_down(54);
    bool upper = shifted ^ (caps_lock != 0);

    for (size_t i = 0; i < sizeof(letters) / sizeof(letters[0]); ++i) {
        if (letters[i].code == keycode) {
            char ch = letters[i].value;
            return upper ? (char)(ch - 'a' + 'A') : ch;
        }
    }
    if (keycode >= 2U && keycode <= 11U)
        return shifted ? shifted_digits[keycode - 2U] :
                         normal_digits[keycode - 2U];

    switch (keycode) {
    case 28: return '\n';
    case 14: return '\b';
    case 15: return '\t';
    case 57: return ' ';
    case 12: return shifted ? '_' : '-';
    case 13: return shifted ? '+' : '=';
    case 26: return shifted ? '{' : '[';
    case 27: return shifted ? '}' : ']';
    case 43: return shifted ? '|' : '\\';
    case 39: return shifted ? ':' : ';';
    case 40: return shifted ? '"' : '\'';
    case 41: return shifted ? '~' : '`';
    case 51: return shifted ? '<' : ',';
    case 52: return shifted ? '>' : '.';
    case 53: return shifted ? '?' : '/';
    case 96: return '\n'; /* keypad Enter */
    case 98: return '/';
    default: return 0;
    }
}

void input_keyboard_keycode(uint16_t keycode, bool pressed)
{
    if (keycode >= INPUT_KEY_MAX)
        return;

    bool was_down = input_key_down(keycode);
    if (!pressed) {
        input_report_key(keycode, 0);
        return;
    }

    if (keycode == 58U && !was_down)
        caps_lock ^= 1U;

    /* Desktop navigation uses Ctrl+Arrow so ordinary arrows remain available
     * to applications and terminal line editing. Ctrl state is normalized by
     * this shared path for both PS/2 Set-1 and USB HID boot reports. */
    bool control_down = input_key_down(29U) || input_key_down(97U);
    if (control_down) {
        switch (keycode) {
        case 103: keyboard_pointer_dy -= 16; break; /* Ctrl+Up */
        case 108: keyboard_pointer_dy += 16; break; /* Ctrl+Down */
        case 105: keyboard_pointer_dx -= 16; break; /* Ctrl+Left */
        case 106: keyboard_pointer_dx += 16; break; /* Ctrl+Right */
        default: break;
        }
        /* Ctrl+Enter and keypad Ctrl+Enter activate the control under the
         * keyboard pointer once per physical key press (not typematic repeat). */
        if ((keycode == 28U || keycode == 96U) && !was_down)
            keyboard_pointer_click_pending = true;
    }
    if (keyboard_pointer_dx > 4096) keyboard_pointer_dx = 4096;
    if (keyboard_pointer_dx < -4096) keyboard_pointer_dx = -4096;
    if (keyboard_pointer_dy > 4096) keyboard_pointer_dy = 4096;
    if (keyboard_pointer_dy < -4096) keyboard_pointer_dy = -4096;

    /* A repeated PS/2 make code is a key-repeat event. USB boot reports only
       call this for transitions, so USB arrow repeat is synthesized below. */
    input_report_key(keycode, was_down ? 2 : 1);

    char ch = keycode_to_ascii(keycode);
    if (ch && !((keycode == 28U || keycode == 96U) && control_down))
        queue_character(ch);
}

static bool report_has_usage(const uint8_t *keys, uint8_t usage)
{
    for (uint32_t i = 0; i < 6U; i++)
        if (keys[i] == usage)
            return true;
    return false;
}

void input_keyboard_boot_report(const uint8_t *report, size_t length)
{
    static const uint8_t modifier_usages[8] = {
        0xE0, 0xE1, 0xE2, 0xE3, 0xE4, 0xE5, 0xE6, 0xE7
    };
    if (!report || length < 8U)
        return;

    uint8_t modifiers = report[0];
    const uint8_t *keys = &report[2];

    for (uint32_t bit = 0; bit < 8U; bit++) {
        uint8_t mask = (uint8_t)(1U << bit);
        uint16_t keycode = hid_usage_to_keycode(modifier_usages[bit]);
        if (keycode)
            input_keyboard_keycode(keycode, (modifiers & mask) != 0);
    }

    /* ErrorRollOver (usage 1) means the key array is not trustworthy. */
    bool rollover = false;
    for (uint32_t i = 0; i < 6U; i++)
        if (keys[i] == 1U)
            rollover = true;
    if (rollover) {
        input_sync();
        return;
    }

    for (uint32_t i = 0; i < 6U; i++) {
        uint8_t old_usage = previous_keys[i];
        if (old_usage && !report_has_usage(keys, old_usage)) {
            uint16_t code = hid_usage_to_keycode(old_usage);
            if (code) {
                input_report_key(code, 0);
            }
        }
    }

    for (uint32_t i = 0; i < 6U; i++) {
        uint8_t usage = keys[i];
        if (!usage || report_has_usage(previous_keys, usage))
            continue;
        uint16_t code = hid_usage_to_keycode(usage);
        if (code) {
            input_keyboard_keycode(code, true);
        }
    }

    /* Boot-keyboard reports repeat at the interrupt polling interval. Use
       report counts only for the four navigation keys; ordinary text keys
       remain transition-driven until a general typematic timer is available. */
    static const uint8_t arrow_usages[4] = { 0x52, 0x51, 0x50, 0x4F };
    static const uint16_t arrow_codes[4] = { 103, 108, 105, 106 };
    for (uint32_t a = 0; a < 4U; ++a) {
        if (!report_has_usage(keys, arrow_usages[a])) {
            usb_arrow_repeat[a] = 0;
            continue;
        }
        if (report_has_usage(previous_keys, arrow_usages[a])) {
            if (usb_arrow_repeat[a] < 255U)
                usb_arrow_repeat[a]++;
            if (usb_arrow_repeat[a] >= 25U) {
                usb_arrow_repeat[a] = 20U; /* repeat every 5 reports */
                input_keyboard_keycode(arrow_codes[a], true);
            }
        } else {
            usb_arrow_repeat[a] = 0;
        }
    }

    for (uint32_t i = 0; i < 6U; i++)
        previous_keys[i] = keys[i];
    input_sync();
}

void input_keyboard_take_pointer_delta(int32_t *dx, int32_t *dy)
{
    if (dx) *dx = keyboard_pointer_dx;
    if (dy) *dy = keyboard_pointer_dy;
    keyboard_pointer_dx = 0;
    keyboard_pointer_dy = 0;
}

bool input_keyboard_take_pointer_click(void)
{
    bool pending = keyboard_pointer_click_pending;
    keyboard_pointer_click_pending = false;
    return pending;
}

int input_keyboard_getchar(void)
{
    if (character_tail == character_head)
        return -1;
    __asm__ volatile ("" ::: "memory");
    char ch = character_queue[character_tail];
    character_tail = (character_tail + 1U) & INPUT_CHAR_MASK;
    return (unsigned char)ch;
}
