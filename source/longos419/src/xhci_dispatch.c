#include "xhci_dispatch.h"
static xhci_cmd_t*cmd;static xhci_endpoint_t*endpoint;
void xhci_dispatch_init(xhci_cmd_t*c,xhci_endpoint_t*ep){cmd=c;endpoint=ep;}
void xhci_dispatch_event(const xhci_trb_t*t){
 if(!t)return;u32 type=(t->d3>>10)&0x3f;
 if(type==TRB_CMD_COMPLETION){
  if(cmd){cmd->last_cc=(t->d2>>24)&0xff;cmd->last_slot=(u8)(t->d3>>24);cmd->complete=true;}
 }else if(type==TRB_TRANSFER_EVENT){
  if(endpoint){extern void xhci_handle_transfer_event(u32,u32,u32);
   xhci_handle_transfer_event((t->d3>>24)&0xff,(t->d3>>16)&0x1f,(t->d2>>24)&0xff);}
 }
}
