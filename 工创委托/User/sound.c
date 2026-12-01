
#include "sound.h"
#include "RFID.h"
#include <string.h>

typedef enum {
    SOUND_BOOT_WAIT,
    SOUND_COMMAND_SEND,
    SOUND_COMMAND_DRAIN,
    SOUND_COMMAND_GAP,
    SOUND_READY,
    SOUND_TEXT_SEND,
    SOUND_TEXT_DRAIN
} sound_state_t;

typedef struct {
    uint8_t length;
    uint8_t text[SOUND_MAX_TEXT_SIZE];
} sound_message_t;

static const uint8_t sound_commands[3][4] = {
    {'<', 'S', '>', '3'}, {'<', 'V', '>', '6'}, {'<', 'I', '>', '0'}
};
static const uint16_t sound_command_gaps[3] = {80u, 80u, 200u};
static sound_message_t sound_queue[SOUND_QUEUE_CAPACITY];
static uint8_t sound_head, sound_tail, sound_count;
static uint8_t sound_offset, sound_command_index;
static uint32_t sound_phase_ms;
static sound_state_t sound_state;
static Sound_Stats sound_stats;

void Sound_Init(uint32_t now_ms)
{
    sound_head = sound_tail = sound_count = 0u;
    sound_offset = sound_command_index = 0u;
    sound_phase_ms = now_ms;
    sound_state = SOUND_BOOT_WAIT;
    memset(&sound_stats, 0, sizeof(sound_stats));
}

uint8_t Sound_QueueText(const uint8_t *text, uint8_t length)
{
    sound_message_t *message;

    if (text == 0 || length == 0u || length > SOUND_MAX_TEXT_SIZE ||
        sound_count == SOUND_QUEUE_CAPACITY) {
        return 0u;
    }
    /* 队列只有主循环访问；复制后调用者可立刻复用 RFID_Frame。 */
    message = &sound_queue[sound_head];
    message->length = length;
    memcpy(message->text, text, length);
    sound_head = (uint8_t)((sound_head + 1u) % SOUND_QUEUE_CAPACITY);
    ++sound_count;
    ++sound_stats.submitted_texts;
    return 1u;
}

void Sound_Task(uint32_t now_ms)
{
    uint8_t reply;
    sound_message_t *message;

    /* 回复协议未确认，只保留调试信息，不能把任意回复当成播放完成。 */
    while (Beer_TryReadByte(&reply) != 0u) {
        sound_stats.last_received_byte = reply;
        ++sound_stats.received_bytes;
    }

    switch (sound_state) {
    case SOUND_BOOT_WAIT:
        if ((uint32_t)(now_ms - sound_phase_ms) >= SOUND_STARTUP_MS) {
            sound_state = SOUND_COMMAND_SEND;
        }
        break;
    case SOUND_COMMAND_SEND:
        if (Beer_TryWriteByte(sound_commands[sound_command_index][sound_offset])) {
            if (++sound_offset == 4u) {
                sound_offset = 0u;
                sound_state = SOUND_COMMAND_DRAIN;
            }
        }
        break;
    case SOUND_COMMAND_DRAIN:
        if (Beer_TxComplete()) {
            sound_phase_ms = now_ms;
            sound_state = SOUND_COMMAND_GAP;
        }
        break;
    case SOUND_COMMAND_GAP:
        if ((uint32_t)(now_ms - sound_phase_ms) >=
            sound_command_gaps[sound_command_index]) {
            if (++sound_command_index < 3u) {
                sound_state = SOUND_COMMAND_SEND;
            } else {
                sound_stats.ready = 1u;
                sound_state = SOUND_READY;
            }
        }
        break;
    case SOUND_READY:
        if (sound_count != 0u) {
            sound_offset = 0u;
            sound_state = SOUND_TEXT_SEND;
        }
        break;
    case SOUND_TEXT_SEND:
        message = &sound_queue[sound_tail];
        if (Beer_TryWriteByte(message->text[sound_offset])) {
            if (++sound_offset == message->length) {
                sound_state = SOUND_TEXT_DRAIN;
            }
        }
        break;
    case SOUND_TEXT_DRAIN:
        if (Beer_TxComplete()) {
            sound_tail = (uint8_t)((sound_tail + 1u) % SOUND_QUEUE_CAPACITY);
            --sound_count;
            ++sound_stats.transmitted_texts;
            sound_state = SOUND_READY;
        }
        break;
    default:
        Sound_Init(now_ms);
        break;
    }
}

void Sound_GetStats(Sound_Stats *stats)
{
    if (stats != 0) {
        *stats = sound_stats;
        stats->queued_texts = sound_count;
    }
}
