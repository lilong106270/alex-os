#include "xhci_completion.h"
void xhci_completion_reset(xhci_completion_t*c){ c->done=0;c->cc=0;c->slot=0;c->endpoint=0;c->trb_ptr=0;c->residual=0; }
void xhci_completion_signal(xhci_completion_t*c,u32 cc,u32 slot,u32 ep,u64 ptr,u32 residual){
    c->cc=cc;c->slot=slot;c->endpoint=ep;c->trb_ptr=ptr;c->residual=residual; c->done=1;
}
bool xhci_completion_wait(xhci_completion_t*c,u32 spins){
    while(spins--){ if(c->done) return c->cc==1; __asm__ volatile("pause"); }
    return false;
}
