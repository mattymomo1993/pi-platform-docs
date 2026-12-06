/*
 * Pi Link — Flipper Zero external app
 * -----------------------------------
 * Connects the Flipper to a Raspberry Pi Zero over the GPIO UART (pins 13/14,
 * USART1 / PB6-PB7, 3.3 V, 115200 8N1). The Flipper is the handheld UI; the Pi
 * is the Linux brain. The app:
 *   - receives text lines from the Pi and shows them (lines starting with
 *     "STATUS " update the header; everything else scrolls in a small log),
 *   - sends a command when you press a button:
 *         OK   -> "CMD scan\n"
 *         Up   -> "CMD status\n"
 *         Down -> "CMD devices\n"
 *         Back -> exit
 *
 * Modeled on the firmware's official debug/uart_echo app. Targets OFW API
 * (furi_hal_serial). Build with ufbt (see application.fam).
 */

#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_serial.h>
#include <gui/gui.h>
#include <input/input.h>
#include <string.h>

#define UART_BAUD    115200
#define RX_BUF_SIZE  256
#define LOG_LINES    3
#define LINE_LEN     40

typedef enum {
    WorkerEvtStop = (1 << 0),
    WorkerEvtRx   = (1 << 1),
} WorkerEvt;

#define WORKER_EVENTS (WorkerEvtStop | WorkerEvtRx)

typedef struct {
    Gui* gui;
    ViewPort* view_port;
    FuriMessageQueue* input_queue;
    FuriThread* worker_thread;
    FuriStreamBuffer* rx_stream;
    FuriHalSerialHandle* serial;
    FuriMutex* mutex;

    char lines[LOG_LINES][LINE_LEN];
    int line_count;
    char status[LINE_LEN];
    uint32_t rx_bytes;
} PiLink;

/* ---------- GUI ---------- */

static void pi_link_draw_cb(Canvas* canvas, void* ctx) {
    PiLink* app = ctx;
    furi_mutex_acquire(app->mutex, FuriWaitForever);

    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, "Pi Link");
    canvas_draw_line(canvas, 0, 12, 128, 12);

    canvas_set_font(canvas, FontSecondary);
    char hdr[LINE_LEN + 12];
    snprintf(hdr, sizeof(hdr), "rx:%lu %s", (unsigned long)app->rx_bytes, app->status);
    canvas_draw_str(canvas, 2, 22, hdr);

    int y = 33;
    for(int i = 0; i < app->line_count; i++) {
        canvas_draw_str(canvas, 2, y, app->lines[i]);
        y += 10;
    }

    canvas_draw_str(canvas, 2, 62, "OK:scan Up:stat Dn:dev Back:exit");
    furi_mutex_release(app->mutex);
}

static void pi_link_input_cb(InputEvent* event, void* ctx) {
    PiLink* app = ctx;
    furi_message_queue_put(app->input_queue, event, FuriWaitForever);
}

/* ---------- UART ---------- */

/* Runs in ISR context — keep it tiny: stash the byte and wake the worker. */
static void pi_link_rx_cb(FuriHalSerialHandle* handle, FuriHalSerialRxEvent event, void* ctx) {
    PiLink* app = ctx;
    if(event == FuriHalSerialRxEventData) {
        uint8_t data = furi_hal_serial_async_rx(handle);
        furi_stream_buffer_send(app->rx_stream, &data, 1, 0);
        furi_thread_flags_set(furi_thread_get_id(app->worker_thread), WorkerEvtRx);
    }
}

static void pi_link_send(PiLink* app, const char* s) {
    furi_hal_serial_tx(app->serial, (const uint8_t*)s, strlen(s));
}

static void pi_link_push_line(PiLink* app, const char* line) {
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    if(strncmp(line, "STATUS ", 7) == 0) {
        strncpy(app->status, line + 7, LINE_LEN - 1);
        app->status[LINE_LEN - 1] = '\0';
    } else if(app->line_count < LOG_LINES) {
        strncpy(app->lines[app->line_count], line, LINE_LEN - 1);
        app->lines[app->line_count][LINE_LEN - 1] = '\0';
        app->line_count++;
    } else {
        for(int i = 1; i < LOG_LINES; i++) memcpy(app->lines[i - 1], app->lines[i], LINE_LEN);
        strncpy(app->lines[LOG_LINES - 1], line, LINE_LEN - 1);
        app->lines[LOG_LINES - 1][LINE_LEN - 1] = '\0';
    }
    furi_mutex_release(app->mutex);
}

/* Drains raw bytes into whole lines and updates the model. */
static int32_t pi_link_worker(void* ctx) {
    PiLink* app = ctx;
    char linebuf[LINE_LEN];
    size_t pos = 0;

    while(true) {
        uint32_t events = furi_thread_flags_wait(WORKER_EVENTS, FuriFlagWaitAny, FuriWaitForever);
        furi_check((events & FuriFlagError) == 0);
        if(events & WorkerEvtStop) break;

        if(events & WorkerEvtRx) {
            uint8_t b;
            while(furi_stream_buffer_receive(app->rx_stream, &b, 1, 0) == 1) {
                app->rx_bytes++;
                if(b == '\n' || b == '\r' || pos >= LINE_LEN - 1) {
                    if(pos > 0) {
                        linebuf[pos] = '\0';
                        pi_link_push_line(app, linebuf);
                        pos = 0;
                    }
                } else {
                    linebuf[pos++] = (char)b;
                }
            }
            view_port_update(app->view_port);
        }
    }
    return 0;
}

/* ---------- main ---------- */

int32_t pi_link_app(void* p) {
    UNUSED(p);
    PiLink* app = malloc(sizeof(PiLink));
    memset(app, 0, sizeof(PiLink));
    strncpy(app->status, "waiting for Pi...", LINE_LEN - 1);

    app->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->rx_stream = furi_stream_buffer_alloc(RX_BUF_SIZE, 1);
    app->input_queue = furi_message_queue_alloc(8, sizeof(InputEvent));

    app->worker_thread = furi_thread_alloc_ex("PiLinkWorker", 2048, pi_link_worker, app);
    furi_thread_start(app->worker_thread);

    app->view_port = view_port_alloc();
    view_port_draw_callback_set(app->view_port, pi_link_draw_cb, app);
    view_port_input_callback_set(app->view_port, pi_link_input_cb, app);
    app->gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);

    /* Acquire the external GPIO USART (pins 13 TX / 14 RX). */
    app->serial = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    furi_check(app->serial);
    furi_hal_serial_init(app->serial, UART_BAUD);
    furi_hal_serial_async_rx_start(app->serial, pi_link_rx_cb, app, false);

    pi_link_send(app, "HELLO flipper\n");

    InputEvent event;
    bool running = true;
    while(running) {
        if(furi_message_queue_get(app->input_queue, &event, FuriWaitForever) == FuriStatusOk) {
            if(event.type == InputTypeShort) {
                switch(event.key) {
                    case InputKeyBack:  running = false;               break;
                    case InputKeyOk:    pi_link_send(app, "CMD scan\n");    break;
                    case InputKeyUp:    pi_link_send(app, "CMD status\n");  break;
                    case InputKeyDown:  pi_link_send(app, "CMD devices\n"); break;
                    default: break;
                }
            }
        }
    }

    /* Teardown (same order as the official uart_echo app). */
    furi_hal_serial_deinit(app->serial);
    furi_hal_serial_control_release(app->serial);

    furi_thread_flags_set(furi_thread_get_id(app->worker_thread), WorkerEvtStop);
    furi_thread_join(app->worker_thread);
    furi_thread_free(app->worker_thread);

    gui_remove_view_port(app->gui, app->view_port);
    furi_record_close(RECORD_GUI);
    view_port_free(app->view_port);
    furi_message_queue_free(app->input_queue);
    furi_stream_buffer_free(app->rx_stream);
    furi_mutex_free(app->mutex);
    free(app);
    return 0;
}
