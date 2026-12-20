#include "device.h"
/* s98 P7: table sizes were current-usage caps (framework gap
   list); expanded with headroom, registration still fails
   loudly (returns false) past the cap. */
#define DEVICE_MAX 512
#define DRIVER_MAX 128
static device_t devs[DEVICE_MAX]; static driver_t* drivers[DRIVER_MAX]; static u32 nd,nr;
void device_init(void){nd=nr=0;}
static void bind(device_t*d){for(u32 i=0;i<nr;i++)if(drivers[i]->probe&&drivers[i]->probe(d)){d->driver=drivers[i];if(drivers[i]->start)drivers[i]->start(d);return;}}
bool driver_register(driver_t*d){if(!d||nr>=DRIVER_MAX)return false;drivers[nr++]=d;for(u32 i=0;i<nd;i++)if(!devs[i].driver)bind(&devs[i]);return true;}
bool device_register(device_t*d){if(!d||nd>=DEVICE_MAX)return false;d->id=nd+1;devs[nd]=*d;bind(&devs[nd]);nd++;return true;}
u32 device_count(void){return nd;} const device_t*device_get(u32 i){return i<nd?&devs[i]:0;}
