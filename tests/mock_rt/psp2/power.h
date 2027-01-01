#ifndef MOCKRT_POWER_H
#define MOCKRT_POWER_H
static inline int scePowerGetBatteryTemp(void) { return 3140; }
static inline int scePowerGetBatteryLifePercent(void) { return 80; }
static inline int scePowerGetBatteryRemainCapacity(void) { return 1700; }
static inline int scePowerGetBatteryVolt(void) { return 3900; }
static inline int scePowerIsPowerOnline(void) { return 0; }
#endif
