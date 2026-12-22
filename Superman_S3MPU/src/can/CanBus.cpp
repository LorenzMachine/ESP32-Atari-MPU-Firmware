#include "CanBus.h"
#include "driver/twai.h"
#include "../hw/BoardPins.h"
#include "../machine/Machine.h"

namespace canbus {

static bool gOk = false;
static ModeFn gMode = nullptr;
static volatile uint32_t gSent = 0, gReceived = 0, gTxFail = 0;

static uint64_t lampBits() {
  uint64_t v = 0;
  for (uint8_t n = 0; n < 64; n++) if (machine::lamp(n)) v |= (1ULL << n);
  return v;
}
static uint64_t switchBits() {
  uint64_t v = 0;
  for (uint8_t n = 0; n < 64; n++) if (machine::switchClosed(n)) v |= (1ULL << n);
  return v;
}

static void send(uint32_t id, const void *data, uint8_t len) {
  twai_message_t m = {};
  m.identifier = id;
  m.data_length_code = len;
  memcpy(m.data, data, len);
  if (twai_transmit(&m, 0) == ESP_OK) gSent++;
  else gTxFail++;
}

static void canTask(void *) {
  uint64_t lastLamps = ~0ULL, lastSwitches = ~0ULL;
  uint32_t lastPeriodic = 0;
  for (;;) {
    twai_message_t rx;
    while (twai_receive(&rx, 0) == ESP_OK) gReceived++;

    twai_status_info_t st = {};
    if (twai_get_status_info(&st) != ESP_OK) st.state = TWAI_STATE_RECOVERING;
    if (st.state == TWAI_STATE_BUS_OFF) twai_initiate_recovery();
    else if (st.state == TWAI_STATE_STOPPED) twai_start();

    uint32_t now = millis();
    uint64_t lamps = lampBits(), switches = switchBits();
    bool periodic = (now - lastPeriodic) >= 500;
    if (st.state == TWAI_STATE_RUNNING && st.msgs_to_tx < 3) {
      if (lamps != lastLamps || periodic) { send(0x100, &lamps, 8); lastLamps = lamps; }
      if (switches != lastSwitches || periodic) { send(0x101, &switches, 8); lastSwitches = switches; }
      if (periodic) {
        uint8_t status[6];
        status[0] = gMode ? (uint8_t)gMode() : '?';
        status[1] = machine::coilsArmed();
        uint32_t ticks = machine::tickCount();
        memcpy(&status[2], &ticks, 4);
        send(0x102, status, 6);
        lastPeriodic = now;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}

bool begin(ModeFn mode) {
  gMode = mode;
  twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)pins::kCanTx, (gpio_num_t)pins::kCanRx, TWAI_MODE_NORMAL);
  g.tx_queue_len = 8;
  g.rx_queue_len = 16;
  twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
  twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
  gOk = twai_driver_install(&g, &t, &f) == ESP_OK && twai_start() == ESP_OK;
  if (gOk) xTaskCreatePinnedToCore(canTask, "can", 3072, nullptr, 1, nullptr, 0);
  return gOk;
}

void printStatus(Print &out) {
  twai_status_info_t st = {};
  if (gOk) twai_get_status_info(&st);
  static const char *names[] = { "stopped", "running", "bus-off", "recovering" };
  out.printf("CAN %s, state %s, sent %lu, failed %lu, received %lu, tx errors %lu\n", gOk ? "on" : "off",
             gOk ? names[st.state & 3] : "-", (unsigned long)gSent, (unsigned long)gTxFail, (unsigned long)gReceived,
             (unsigned long)st.tx_error_counter);
}

}  // namespace canbus
