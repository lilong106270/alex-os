/* gtkhello - P6b step 6b: a real GTK3 program against the Alex OS
 * compositor. One window (default 320x200) with a button; prints
 * GHELLO markers: SHOWN once the window is mapped, CLICKED on
 * button activation, KEY <code> on any key press. Exits after the
 * click + one key have both been seen (or when killed). */
#include <gtk/gtk.h>
#include <stdio.h>
#include <signal.h>
#include <execinfo.h>
#include <unistd.h>
#include <stdlib.h>

static void crash_handler(int sig, siginfo_t* si, void* uc){
  (void)uc;
  char b[128]; int n = 0;
  const char* p = "GHELLO CRASH sig=";
  while(*p) b[n++] = *p++;
  b[n++] = (char)('0' + (sig / 10) % 10); b[n++] = (char)('0' + sig % 10);
  p = " addr=0x";
  while(*p) b[n++] = *p++;
  unsigned long a = (unsigned long)si->si_addr;
  for(int sh = 60; sh >= 0; sh -= 4){ int d = (int)((a >> sh) & 15); b[n++] = (char)(d < 10 ? '0' + d : 'a' + d - 10); }
  b[n++] = '\n';
  if(write(2, b, n) < 0){}
  void* bt[24]; int m = backtrace(bt, 24);
  backtrace_symbols_fd(bt, m, 2);
  _exit(139);
}

static int got_click, got_key;

static void maybe_done(void){
  if(got_click && got_key){
    printf("GHELLO DONE OK\n"); fflush(stdout);
    gtk_main_quit();
  }
}

static gboolean on_btn_event(GtkWidget* w, GdkEventButton* ev, gpointer d){
  (void)w; (void)d;
  printf("GHELLO BTNEV type=%d x=%.0f y=%.0f\n", (int)ev->type, ev->x, ev->y);
  fflush(stdout);
  return FALSE;
}

static void on_clicked(GtkWidget* w, gpointer d){
  (void)w; (void)d;
  got_click = 1;
  printf("GHELLO CLICKED\n"); fflush(stdout);
  maybe_done();
}

static gboolean on_key(GtkWidget* w, GdkEventKey* ev, gpointer d){
  (void)w; (void)d;
  got_key = 1;
  printf("GHELLO KEY hardware=%u keyval=%u\n", ev->hardware_keycode, ev->keyval);
  fflush(stdout);
  maybe_done();
  return FALSE;
}

static void on_show(GtkWidget* w, gpointer d){
  (void)w; (void)d;
  printf("GHELLO SHOWN\n"); fflush(stdout);
}

int main(int argc, char** argv){
  struct sigaction sa; sa.sa_sigaction = crash_handler; sigemptyset(&sa.sa_mask);
  sa.sa_flags = SA_SIGINFO;
  sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGABRT, &sa, 0);
  gtk_init(&argc, &argv);
  GtkWidget* win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  gtk_window_set_title(GTK_WINDOW(win), "GHELLO");
  gtk_window_set_default_size(GTK_WINDOW(win), 320, 200);
  GtkWidget* btn = gtk_button_new_with_label("Click me");
  gtk_container_add(GTK_CONTAINER(win), btn);
  g_signal_connect(btn, "clicked", G_CALLBACK(on_clicked), 0);
  g_signal_connect(btn, "button-press-event", G_CALLBACK(on_btn_event), 0);
  g_signal_connect(btn, "button-release-event", G_CALLBACK(on_btn_event), 0);
  g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), 0);
  g_signal_connect(win, "show", G_CALLBACK(on_show), 0);
  g_signal_connect(win, "destroy", G_CALLBACK(gtk_main_quit), 0);
  gtk_widget_show_all(win);
  printf("GHELLO STARTED\n"); fflush(stdout);
  gtk_main();
  return 0;
}
