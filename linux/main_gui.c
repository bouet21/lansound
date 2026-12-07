#define _GNU_SOURCE
#include "engine.h"

#include <gtk/gtk.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    lns_config cfg;
    lns_sender *sender;
    lns_receiver *receiver;
    lns_discovery *discovery;

    int is_sender_mode;
    int receiver_muted;
    char exec_path[512];

    /* VU meter state */
    float vu_send_l, vu_send_r, peak_send_l, peak_send_r;
    float vu_recv_l, vu_recv_r, peak_recv_l, peak_recv_r;

    /* Device lists */
    lns_device_info send_devs[LNS_MAX_DEVICES];
    int send_dev_count;
    lns_device_info recv_devs[LNS_MAX_DEVICES];
    int recv_dev_count;

    /* Discovered senders */
    lns_discovered_sender discovered[LNS_MAX_DISCOVERED];
    int discovered_count;

    /* GTK Widgets */
    GtkWidget *window;
    GtkWidget *lbl_header_status;
    GtkWidget *notebook;

    /* Sender widgets */
    GtkWidget *cmb_send_dev;
    GtkWidget *ent_stream_name;
    GtkWidget *spn_send_port;
    GtkWidget *cmb_delivery;
    GtkWidget *cmb_quality;
    GtkWidget *btn_send_toggle;
    GtkWidget *da_vu_send;
    GtkWidget *lbl_send_stats;
    GtkWidget *lbl_local_ips;
    GtkWidget *txt_clients;

    /* Receiver widgets */
    GtkWidget *lst_discovered;
    GtkWidget *ent_target_ip;
    GtkWidget *spn_recv_port;
    GtkWidget *chk_recv_mc;
    GtkWidget *cmb_recv_dev;
    GtkWidget *cmb_latency;
    GtkWidget *scl_volume;
    GtkWidget *lbl_vol_val;
    GtkWidget *btn_mute;
    GtkWidget *btn_recv_toggle;
    GtkWidget *da_vu_recv;
    GtkWidget *lbl_recv_stats;

    /* Footer */
    GtkWidget *chk_autostart;
} app_ui;

static float to_perceptual(float linear) {
    if (linear <= 0.0005f) return 0.0f;
    if (linear >= 1.0f) return 1.0f;
    double db = 20.0 * log10((double)linear);
    double norm = (db + 54.0) / 54.0;
    if (norm < 0.0) return 0.0f;
    if (norm > 1.0) return 1.0f;
    return (float)norm;
}

static void draw_vu_channel(cairo_t *cr, double x, double y, double w, double h,
                            float level, float peak, const char *label) {
    cairo_set_source_rgb(cr, 0.58, 0.64, 0.72);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 10.0);
    cairo_move_to(cr, x, y + h - 1);
    cairo_show_text(cr, label);

    double bx = x + 16.0;
    double bw = w - 18.0;
    if (bw < 10.0) return;

    cairo_set_source_rgb(cr, 0.15, 0.15, 0.18);
    cairo_rectangle(cr, bx, y, bw, h);
    cairo_fill(cr);

    double fw = bw * (double)level;
    if (fw > 1.0) {
        cairo_pattern_t *pat = cairo_pattern_create_linear(bx, 0, bx + bw, 0);
        cairo_pattern_add_color_stop_rgb(pat, 0.0, 0.13, 0.77, 0.37);
        cairo_pattern_add_color_stop_rgb(pat, 0.75, 0.92, 0.70, 0.03);
        cairo_pattern_add_color_stop_rgb(pat, 1.0, 0.94, 0.27, 0.27);
        cairo_set_source(cr, pat);
        cairo_rectangle(cr, bx, y, fw, h);
        cairo_fill(cr);
        cairo_pattern_destroy(pat);
    }

    if (peak > 0.02f) {
        double px = bx + bw * (double)peak;
        if (px > bx + bw - 2.0) px = bx + bw - 2.0;
        cairo_set_source_rgb(cr, 0.95, 0.95, 0.96);
        cairo_rectangle(cr, px, y, 2.0, h);
        cairo_fill(cr);
    }
}

static gboolean on_draw_vu_send(GtkWidget *w, cairo_t *cr, gpointer data) {
    app_ui *ui = (app_ui *)data;
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    double bh = (double)(height - 6) / 2.0;
    if (bh < 6.0) bh = 6.0;
    draw_vu_channel(cr, 0, 1, width, bh, ui->vu_send_l, ui->peak_send_l, "L");
    draw_vu_channel(cr, 0, 4 + bh, width, bh, ui->vu_send_r, ui->peak_send_r, "R");
    return FALSE;
}

static gboolean on_draw_vu_recv(GtkWidget *w, cairo_t *cr, gpointer data) {
    app_ui *ui = (app_ui *)data;
    int width = gtk_widget_get_allocated_width(w);
    int height = gtk_widget_get_allocated_height(w);
    double bh = (double)(height - 6) / 2.0;
    if (bh < 6.0) bh = 6.0;
    draw_vu_channel(cr, 0, 1, width, bh, ui->vu_recv_l, ui->peak_recv_l, "L");
    draw_vu_channel(cr, 0, 4 + bh, width, bh, ui->vu_recv_r, ui->peak_recv_r, "R");
    return FALSE;
}

static int get_selected_latency(app_ui *ui) {
    int idx = gtk_combo_box_get_active(GTK_COMBO_BOX(ui->cmb_latency));
    switch (idx) {
        case 0: return 15;
        case 1: return 30;
        case 2: return 60;
        case 3: return 120;
        default: return 30;
    }
}

static void save_ui_config(app_ui *ui) {
    snprintf(ui->cfg.mode, sizeof(ui->cfg.mode), "%s", ui->is_sender_mode ? "sender" : "receiver");
    snprintf(ui->cfg.stream_name, sizeof(ui->cfg.stream_name), "%s", gtk_entry_get_text(GTK_ENTRY(ui->ent_stream_name)));
    ui->cfg.audio_port = (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(ui->is_sender_mode ? ui->spn_send_port : ui->spn_recv_port));
    snprintf(ui->cfg.delivery_mode, sizeof(ui->cfg.delivery_mode), "%s",
             gtk_combo_box_get_active(GTK_COMBO_BOX(ui->cmb_delivery)) == 1 ? "multicast" : "unicast");

    int q = gtk_combo_box_get_active(GTK_COMBO_BOX(ui->cmb_quality));
    if (q == 2) { ui->cfg.sample_rate = 24000; ui->cfg.channels = 2; }
    else if (q == 1) { ui->cfg.sample_rate = 48000; ui->cfg.channels = 1; }
    else { ui->cfg.sample_rate = 48000; ui->cfg.channels = 2; }

    int si = gtk_combo_box_get_active(GTK_COMBO_BOX(ui->cmb_send_dev));
    if (si >= 0 && si < ui->send_dev_count)
        snprintf(ui->cfg.sender_device, sizeof(ui->cfg.sender_device), "%s", ui->send_devs[si].id);

    int ri = gtk_combo_box_get_active(GTK_COMBO_BOX(ui->cmb_recv_dev));
    if (ri >= 0 && ri < ui->recv_dev_count)
        snprintf(ui->cfg.receiver_device, sizeof(ui->cfg.receiver_device), "%s", ui->recv_devs[ri].id);

    snprintf(ui->cfg.last_target_ip, sizeof(ui->cfg.last_target_ip), "%s", gtk_entry_get_text(GTK_ENTRY(ui->ent_target_ip)));
    ui->cfg.latency_ms = get_selected_latency(ui);
    ui->cfg.volume_percent = (int)gtk_range_get_value(GTK_RANGE(ui->scl_volume));
    lns_config_save(&ui->cfg);
}

static void refresh_devices(app_ui *ui) {
    ui->send_dev_count = lns_list_audio_devices(1, ui->send_devs, LNS_MAX_DEVICES);
    ui->recv_dev_count = lns_list_audio_devices(0, ui->recv_devs, LNS_MAX_DEVICES);

    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(ui->cmb_send_dev));
    int s_sel = 0;
    for (int i = 0; i < ui->send_dev_count; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui->cmb_send_dev), ui->send_devs[i].name);
        if (strcmp(ui->send_devs[i].id, ui->cfg.sender_device) == 0) s_sel = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui->cmb_send_dev), s_sel);

    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(ui->cmb_recv_dev));
    int r_sel = 0;
    for (int i = 0; i < ui->recv_dev_count; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui->cmb_recv_dev), ui->recv_devs[i].name);
        if (strcmp(ui->recv_devs[i].id, ui->cfg.receiver_device) == 0) r_sel = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui->cmb_recv_dev), r_sel);
}

static void update_buttons(app_ui *ui) {
    int sending = lns_sender_is_running(ui->sender);
    int receiving = lns_receiver_is_running(ui->receiver);

    gtk_button_set_label(GTK_BUTTON(ui->btn_send_toggle), sending ? "Detener transmision" : "Iniciar transmision");
    GtkStyleContext *sc_s = gtk_widget_get_style_context(ui->btn_send_toggle);
    gtk_style_context_remove_class(sc_s, "btn-green");
    gtk_style_context_remove_class(sc_s, "btn-red");
    gtk_style_context_add_class(sc_s, sending ? "btn-red" : "btn-green");

    gtk_widget_set_sensitive(ui->cmb_send_dev, !sending);
    gtk_widget_set_sensitive(ui->ent_stream_name, !sending);
    gtk_widget_set_sensitive(ui->spn_send_port, !sending);
    gtk_widget_set_sensitive(ui->cmb_delivery, !sending);
    gtk_widget_set_sensitive(ui->cmb_quality, !sending);

    gtk_button_set_label(GTK_BUTTON(ui->btn_recv_toggle), receiving ? "Desconectar" : "Conectar y escuchar");
    GtkStyleContext *sc_r = gtk_widget_get_style_context(ui->btn_recv_toggle);
    gtk_style_context_remove_class(sc_r, "btn-blue");
    gtk_style_context_remove_class(sc_r, "btn-red");
    gtk_style_context_add_class(sc_r, receiving ? "btn-red" : "btn-blue");

    gboolean mc = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui->chk_recv_mc));
    gtk_widget_set_sensitive(ui->ent_target_ip, !receiving && !mc);
    gtk_widget_set_sensitive(ui->spn_recv_port, !receiving);
    gtk_widget_set_sensitive(ui->chk_recv_mc, !receiving);
    gtk_widget_set_sensitive(ui->cmb_recv_dev, !receiving);

    if (sending) {
        gtk_label_set_markup(GTK_LABEL(ui->lbl_header_status), "<span foreground='#22C55E'><b>● Transmitiendo</b></span>");
    } else if (receiving) {
        gtk_label_set_markup(GTK_LABEL(ui->lbl_header_status), "<span foreground='#3B82F6'><b>● Escuchando</b></span>");
    } else {
        gtk_label_set_markup(GTK_LABEL(ui->lbl_header_status), "<span foreground='#A1A1AA'><b>● Inactivo</b></span>");
    }
}

static void show_error(app_ui *ui, const char *msg) {
    GtkWidget *dlg = gtk_message_dialog_new(
        GTK_WINDOW(ui->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_OK, "%s", msg);
    gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
}

static void toggle_sender(app_ui *ui) {
    if (lns_sender_is_running(ui->sender)) {
        lns_sender_stop(ui->sender);
        update_buttons(ui);
        return;
    }
    if (lns_receiver_is_running(ui->receiver)) lns_receiver_stop(ui->receiver);
    save_ui_config(ui);

    char err[256] = {0};
    int mc = (gtk_combo_box_get_active(GTK_COMBO_BOX(ui->cmb_delivery)) == 1);
    if (!lns_sender_start(ui->sender, ui->cfg.sender_device, ui->cfg.stream_name,
                          (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(ui->spn_send_port)),
                          ui->cfg.sample_rate, ui->cfg.channels, mc, ui->cfg.multicast_group,
                          0, err, sizeof(err))) {
        show_error(ui, err);
    }
    update_buttons(ui);
}

static void toggle_receiver(app_ui *ui) {
    if (lns_receiver_is_running(ui->receiver)) {
        lns_receiver_stop(ui->receiver);
        update_buttons(ui);
        return;
    }
    if (lns_sender_is_running(ui->sender)) lns_sender_stop(ui->sender);
    save_ui_config(ui);

    int mc = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui->chk_recv_mc)) ? 1 : 0;
    const char *ip = gtk_entry_get_text(GTK_ENTRY(ui->ent_target_ip));
    if (!mc && (!ip || ip[0] == '\0')) {
        show_error(ui, "Selecciona un emisor de la lista o escribe la IP del PC emisor.");
        return;
    }

    char err[256] = {0};
    if (!lns_receiver_start(ui->receiver, ui->cfg.receiver_device, ip,
                            (int)gtk_spin_button_get_value(GTK_SPIN_BUTTON(ui->spn_recv_port)),
                            mc, ui->cfg.multicast_group, get_selected_latency(ui),
                            (int)gtk_range_get_value(GTK_RANGE(ui->scl_volume)),
                            ui->receiver_muted, 0, err, sizeof(err))) {
        show_error(ui, err);
    }
    update_buttons(ui);
}

static void on_send_clicked(GtkButton *b, gpointer data) { (void)b; toggle_sender((app_ui *)data); }
static void on_recv_clicked(GtkButton *b, gpointer data) { (void)b; toggle_receiver((app_ui *)data); }
static void on_refresh_devs(GtkButton *b, gpointer data) { (void)b; refresh_devices((app_ui *)data); }

static void on_mc_toggled(GtkToggleButton *b, gpointer data) {
    app_ui *ui = (app_ui *)data;
    gtk_widget_set_sensitive(ui->ent_target_ip, !gtk_toggle_button_get_active(b) && !lns_receiver_is_running(ui->receiver));
}

static void on_volume_changed(GtkRange *range, gpointer data) {
    app_ui *ui = (app_ui *)data;
    int v = (int)gtk_range_get_value(range);
    char buf[16];
    snprintf(buf, sizeof(buf), "%d%%", v);
    gtk_label_set_text(GTK_LABEL(ui->lbl_vol_val), buf);
    lns_receiver_set_volume(ui->receiver, v, ui->receiver_muted);
}

static void on_latency_changed(GtkComboBox *c, gpointer data) {
    (void)c;
    app_ui *ui = (app_ui *)data;
    lns_receiver_set_latency(ui->receiver, get_selected_latency(ui));
}

static void on_mute_clicked(GtkButton *b, gpointer data) {
    (void)b;
    app_ui *ui = (app_ui *)data;
    ui->receiver_muted = !ui->receiver_muted;
    lns_receiver_set_volume(ui->receiver, (int)gtk_range_get_value(GTK_RANGE(ui->scl_volume)), ui->receiver_muted);
    gtk_button_set_label(GTK_BUTTON(ui->btn_mute), ui->receiver_muted ? "Activar sonido" : "Silenciar");
}

static void on_autostart_toggled(GtkToggleButton *b, gpointer data) {
    app_ui *ui = (app_ui *)data;
    int en = gtk_toggle_button_get_active(b) ? 1 : 0;
    ui->cfg.autostart_stream = en;
    lns_config_save(&ui->cfg);
    lns_autostart_set(en, ui->exec_path, 1);
}

static void on_tab_switched(GtkNotebook *nb, GtkWidget *page, guint page_num, gpointer data) {
    (void)nb; (void)page;
    app_ui *ui = (app_ui *)data;
    ui->is_sender_mode = (page_num == 0);
}

static void on_discovered_activated(GtkListBox *box, GtkListBoxRow *row, gpointer data) {
    (void)box;
    app_ui *ui = (app_ui *)data;
    int idx = gtk_list_box_row_get_index(row);
    if (idx < 0 || idx >= ui->discovered_count) return;

    lns_discovered_sender *sel = &ui->discovered[idx];
    gtk_entry_set_text(GTK_ENTRY(ui->ent_target_ip), sel->ip);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui->spn_recv_port), sel->audio_port);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui->chk_recv_mc), strcmp(sel->delivery_mode, "multicast") == 0);

    if (lns_receiver_is_running(ui->receiver)) lns_receiver_stop(ui->receiver);
    toggle_receiver(ui);
}

static void refresh_discovered_list(app_ui *ui) {
    lns_discovered_sender found[LNS_MAX_DISCOVERED];
    int n = ui->discovery ? lns_discovery_get(ui->discovery, found, LNS_MAX_DISCOVERED) : 0;

    int changed = (n != ui->discovered_count);
    if (!changed) {
        for (int i = 0; i < n; i++) {
            if (strcmp(found[i].ip, ui->discovered[i].ip) != 0 ||
                found[i].audio_port != ui->discovered[i].audio_port ||
                strcmp(found[i].stream_name, ui->discovered[i].stream_name) != 0) {
                changed = 1;
                break;
            }
        }
    }
    if (!changed && gtk_container_get_children(GTK_CONTAINER(ui->lst_discovered)) != NULL) return;

    ui->discovered_count = n;
    for (int i = 0; i < n; i++) ui->discovered[i] = found[i];

    GList *children = gtk_container_get_children(GTK_CONTAINER(ui->lst_discovered));
    for (GList *it = children; it != NULL; it = it->next) {
        gtk_widget_destroy(GTK_WIDGET(it->data));
    }
    g_list_free(children);

    if (n == 0) {
        GtkWidget *lbl = gtk_label_new("Buscando emisores LANsound en la red local...");
        gtk_widget_set_halign(lbl, GTK_ALIGN_START);
        gtk_widget_set_margin_start(lbl, 8);
        gtk_widget_set_margin_top(lbl, 6);
        gtk_widget_set_margin_bottom(lbl, 6);
        gtk_list_box_insert(GTK_LIST_BOX(ui->lst_discovered), lbl, -1);
    } else {
        for (int i = 0; i < n; i++) {
            char line[320];
            snprintf(line, sizeof(line), "● %s  (%s:%d)  —  %d kHz %s [%s]",
                     found[i].stream_name, found[i].ip, found[i].audio_port,
                     found[i].sample_rate / 1000,
                     found[i].channels == 2 ? "Estereo" : "Mono",
                     found[i].delivery_mode);
            GtkWidget *lbl = gtk_label_new(line);
            gtk_widget_set_halign(lbl, GTK_ALIGN_START);
            gtk_widget_set_margin_start(lbl, 8);
            gtk_widget_set_margin_top(lbl, 5);
            gtk_widget_set_margin_bottom(lbl, 5);
            gtk_list_box_insert(GTK_LIST_BOX(ui->lst_discovered), lbl, -1);
        }
    }
    gtk_widget_show_all(ui->lst_discovered);
}

static gboolean on_ui_tick(gpointer data) {
    app_ui *ui = (app_ui *)data;

    if (lns_sender_is_running(ui->sender)) {
        lns_sender_stats st;
        lns_sender_get_stats(ui->sender, &st);

        float sL = to_perceptual(st.peak_l);
        float sR = to_perceptual(st.peak_r);
        ui->vu_send_l = sL > ui->vu_send_l ? sL : (ui->vu_send_l * 0.78f + sL * 0.22f);
        ui->vu_send_r = sR > ui->vu_send_r ? sR : (ui->vu_send_r * 0.78f + sR * 0.22f);
        if (ui->vu_send_l >= ui->peak_send_l) ui->peak_send_l = ui->vu_send_l; else ui->peak_send_l = fmaxf(0.0f, ui->peak_send_l - 0.015f);
        if (ui->vu_send_r >= ui->peak_send_r) ui->peak_send_r = ui->vu_send_r; else ui->peak_send_r = fmaxf(0.0f, ui->peak_send_r - 0.015f);

        char stats[320];
        snprintf(stats, sizeof(stats), "%s  |  %s  |  %.1f kbps  |  %llu pkts",
                 st.status_text, st.is_audio_active ? "Audio activo" : "Silencio",
                 st.bitrate_kbps, (unsigned long long)st.packets_sent);
        gtk_label_set_text(GTK_LABEL(ui->lbl_send_stats), stats);

        char clients_txt[2048];
        if (gtk_combo_box_get_active(GTK_COMBO_BOX(ui->cmb_delivery)) == 1) {
            snprintf(clients_txt, sizeof(clients_txt), "Modo Multicast activo: cualquier PC en la LAN puede escuchar.");
        } else if (st.client_count == 0) {
            snprintf(clients_txt, sizeof(clients_txt), "Esperando receptores... Abre LANsound en otro PC (Windows o Linux).");
        } else {
            size_t pos = 0;
            clients_txt[0] = '\0';
            for (int i = 0; i < st.client_count && pos + 80 < sizeof(clients_txt); i++) {
                pos += (size_t)snprintf(clients_txt + pos, sizeof(clients_txt) - pos,
                                        "● %s  (%s)\n", st.clients[i].hostname, st.clients[i].ip);
            }
        }
        GtkTextBuffer *tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(ui->txt_clients));
        gtk_text_buffer_set_text(tb, clients_txt, -1);
        gtk_widget_queue_draw(ui->da_vu_send);
    } else if (ui->vu_send_l > 0.001f || ui->vu_send_r > 0.001f) {
        ui->vu_send_l *= 0.7f; ui->vu_send_r *= 0.7f;
        ui->peak_send_l *= 0.7f; ui->peak_send_r *= 0.7f;
        gtk_widget_queue_draw(ui->da_vu_send);
    }

    if (lns_receiver_is_running(ui->receiver)) {
        lns_receiver_stats st;
        lns_receiver_get_stats(ui->receiver, &st);

        float rL = to_perceptual(st.peak_l);
        float rR = to_perceptual(st.peak_r);
        ui->vu_recv_l = rL > ui->vu_recv_l ? rL : (ui->vu_recv_l * 0.78f + rL * 0.22f);
        ui->vu_recv_r = rR > ui->vu_recv_r ? rR : (ui->vu_recv_r * 0.78f + rR * 0.22f);
        if (ui->vu_recv_l >= ui->peak_recv_l) ui->peak_recv_l = ui->vu_recv_l; else ui->peak_recv_l = fmaxf(0.0f, ui->peak_recv_l - 0.015f);
        if (ui->vu_recv_r >= ui->peak_recv_r) ui->peak_recv_r = ui->vu_recv_r; else ui->peak_recv_r = fmaxf(0.0f, ui->peak_recv_r - 0.015f);

        char stats[360];
        snprintf(stats, sizeof(stats), "%s\nBuffer: %.1f ms  |  %.1f kbps  |  Perdida: %.2f%% (%llu pkts)",
                 st.status_text, st.buffer_ms, st.bitrate_kbps, st.packet_loss_pct,
                 (unsigned long long)st.packets_received);
        gtk_label_set_text(GTK_LABEL(ui->lbl_recv_stats), stats);
        gtk_widget_queue_draw(ui->da_vu_recv);
    } else if (ui->vu_recv_l > 0.001f || ui->vu_recv_r > 0.001f) {
        ui->vu_recv_l *= 0.7f; ui->vu_recv_r *= 0.7f;
        ui->peak_recv_l *= 0.7f; ui->peak_recv_r *= 0.7f;
        gtk_widget_queue_draw(ui->da_vu_recv);
    }

    refresh_discovered_list(ui);
    return G_SOURCE_CONTINUE;
}

static void apply_css(void) {
    const char *css =
        "window { background-color: #18181B; color: #F4F4F5; }"
        "notebook header { background-color: #222228; }"
        "button.btn-green { background: #16A34A; color: #FFFFFF; font-weight: bold; padding: 10px; border: none; border-radius: 6px; }"
        "button.btn-green:hover { background: #15803D; }"
        "button.btn-blue { background: #2563EB; color: #FFFFFF; font-weight: bold; padding: 10px; border: none; border-radius: 6px; }"
        "button.btn-blue:hover { background: #1D4ED8; }"
        "button.btn-red { background: #DC2626; color: #FFFFFF; font-weight: bold; padding: 10px; border: none; border-radius: 6px; }"
        "button.btn-red:hover { background: #B91C1C; }"
        "list { background-color: #1A1A20; border: 1px solid #34343E; border-radius: 4px; }"
        "textview, textview text { background-color: #1A1A20; color: #E4E4E7; }";

    GtkCssProvider *prov = gtk_css_provider_new();
    gtk_css_provider_load_from_data(prov, css, -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(prov), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(prov);
}

int main(int argc, char **argv) {
    int start_minimized = 0;
    int auto_start = 0;
    const char *cli_mode = NULL;
    const char *cli_target = NULL;
    int cli_port = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--selftest") == 0) return lns_run_selftest();
        else if (strcmp(argv[i], "--minimized") == 0 || strcmp(argv[i], "-m") == 0) start_minimized = 1;
        else if (strcmp(argv[i], "--autostart") == 0 || strcmp(argv[i], "-a") == 0) auto_start = 1;
        else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) cli_mode = argv[++i];
        else if (strcmp(argv[i], "--target") == 0 && i + 1 < argc) cli_target = argv[++i];
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) cli_port = atoi(argv[++i]);
    }

    gtk_init(&argc, &argv);
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, NULL);
    apply_css();

    app_ui ui;
    memset(&ui, 0, sizeof(ui));
    ssize_t n = readlink("/proc/self/exe", ui.exec_path, sizeof(ui.exec_path) - 1);
    if (n > 0) ui.exec_path[n] = '\0';
    else snprintf(ui.exec_path, sizeof(ui.exec_path), "%s", argv[0]);

    lns_config_load(&ui.cfg);
    if (cli_mode && (strcmp(cli_mode, "sender") == 0 || strcmp(cli_mode, "receiver") == 0))
        snprintf(ui.cfg.mode, sizeof(ui.cfg.mode), "%s", cli_mode);
    if (cli_target) snprintf(ui.cfg.last_target_ip, sizeof(ui.cfg.last_target_ip), "%s", cli_target);
    if (cli_port >= 1024 && cli_port <= 65535) ui.cfg.audio_port = cli_port;

    ui.is_sender_mode = (strcmp(ui.cfg.mode, "sender") == 0);
    ui.sender = lns_sender_create();
    ui.receiver = lns_receiver_create();
    ui.discovery = lns_discovery_start();

    ui.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(ui.window), "LANsound — Audio por Red Local");
    gtk_window_set_default_size(GTK_WINDOW(ui.window), 520, 610);
    gtk_window_set_resizable(GTK_WINDOW(ui.window), FALSE);
    gtk_container_set_border_width(GTK_CONTAINER(ui.window), 14);
    g_signal_connect(ui.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);

    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_add(GTK_CONTAINER(ui.window), root);

    /* Header */
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *title_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    GtkWidget *lbl_title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(lbl_title), "<span size='15000'><b>LANsound</b></span>");
    gtk_widget_set_halign(lbl_title, GTK_ALIGN_START);
    GtkWidget *lbl_sub = gtk_label_new("Audio en tiempo real por LAN (PipeWire / PulseAudio)");
    gtk_widget_set_halign(lbl_sub, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(title_box), lbl_title, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(title_box), lbl_sub, FALSE, FALSE, 0);

    ui.lbl_header_status = gtk_label_new(NULL);
    gtk_widget_set_halign(ui.lbl_header_status, GTK_ALIGN_END);
    gtk_box_pack_start(GTK_BOX(hdr), title_box, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(hdr), ui.lbl_header_status, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), hdr, FALSE, FALSE, 0);

    /* Notebook Tabs */
    ui.notebook = gtk_notebook_new();
    gtk_box_pack_start(GTK_BOX(root), ui.notebook, TRUE, TRUE, 0);

    /* --- Tab 1: Sender --- */
    GtkWidget *tab_send = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(tab_send), 10);

    GtkWidget *lbl_sd = gtk_label_new("Fuente de audio (Loopback / Monitor):");
    gtk_widget_set_halign(lbl_sd, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(tab_send), lbl_sd, FALSE, FALSE, 0);

    GtkWidget *row_sd = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ui.cmb_send_dev = gtk_combo_box_text_new();
    GtkWidget *btn_ref1 = gtk_button_new_with_label("↻");
    g_signal_connect(btn_ref1, "clicked", G_CALLBACK(on_refresh_devs), &ui);
    gtk_box_pack_start(GTK_BOX(row_sd), ui.cmb_send_dev, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row_sd), btn_ref1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_send), row_sd, FALSE, FALSE, 0);

    GtkWidget *grid_s = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(grid_s), 10);
    gtk_grid_set_row_spacing(GTK_GRID(grid_s), 6);
    ui.ent_stream_name = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(ui.ent_stream_name), ui.cfg.stream_name);
    gtk_widget_set_hexpand(ui.ent_stream_name, TRUE);
    ui.spn_send_port = gtk_spin_button_new_with_range(1024, 65535, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.spn_send_port), ui.cfg.audio_port);

    ui.cmb_delivery = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_delivery), "Unicast (Recomendado Wi-Fi/LAN)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_delivery), "Multicast (239.255.77.77)");
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.cmb_delivery), strcmp(ui.cfg.delivery_mode, "multicast") == 0 ? 1 : 0);

    ui.cmb_quality = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_quality), "Estudio 48 kHz Estereo (1.5 Mbps)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_quality), "Compacto 48 kHz Mono (768 kbps)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_quality), "Ligero 24 kHz Estereo (768 kbps)");
    int q_idx = (ui.cfg.sample_rate == 24000) ? 2 : (ui.cfg.channels == 1 ? 1 : 0);
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.cmb_quality), q_idx);

    gtk_grid_attach(GTK_GRID(grid_s), gtk_label_new("Nombre en LAN:"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid_s), gtk_label_new("Puerto UDP:"), 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(grid_s), ui.ent_stream_name, 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid_s), ui.spn_send_port, 1, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(grid_s), gtk_label_new("Modo de envio:"), 0, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid_s), gtk_label_new("Calidad:"), 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(grid_s), ui.cmb_delivery, 0, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(grid_s), ui.cmb_quality, 1, 3, 1, 1);
    gtk_box_pack_start(GTK_BOX(tab_send), grid_s, FALSE, FALSE, 0);

    ui.btn_send_toggle = gtk_button_new_with_label("Iniciar transmision");
    g_signal_connect(ui.btn_send_toggle, "clicked", G_CALLBACK(on_send_clicked), &ui);
    gtk_box_pack_start(GTK_BOX(tab_send), ui.btn_send_toggle, FALSE, FALSE, 4);

    ui.da_vu_send = gtk_drawing_area_new();
    gtk_widget_set_size_request(ui.da_vu_send, -1, 30);
    g_signal_connect(ui.da_vu_send, "draw", G_CALLBACK(on_draw_vu_send), &ui);
    gtk_box_pack_start(GTK_BOX(tab_send), ui.da_vu_send, FALSE, FALSE, 0);

    ui.lbl_send_stats = gtk_label_new("Listo para transmitir el audio de este PC.");
    gtk_widget_set_halign(ui.lbl_send_stats, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(tab_send), ui.lbl_send_stats, FALSE, FALSE, 0);

    char ips[256], ip_lbl[320];
    lns_get_local_ips(ips, sizeof(ips));
    snprintf(ip_lbl, sizeof(ip_lbl), "Tu IP LAN: %s", ips);
    ui.lbl_local_ips = gtk_label_new(ip_lbl);
    gtk_widget_set_halign(ui.lbl_local_ips, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(tab_send), ui.lbl_local_ips, FALSE, FALSE, 2);

    GtkWidget *lbl_cl = gtk_label_new("Equipos conectados escuchando:");
    gtk_widget_set_halign(lbl_cl, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(tab_send), lbl_cl, FALSE, FALSE, 0);

    ui.txt_clients = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(ui.txt_clients), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(ui.txt_clients), FALSE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(ui.txt_clients)),
                             "Ningun receptor conectado aun.", -1);
    GtkWidget *scr_cl = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(scr_cl, -1, 80);
    gtk_container_add(GTK_CONTAINER(scr_cl), ui.txt_clients);
    gtk_box_pack_start(GTK_BOX(tab_send), scr_cl, TRUE, TRUE, 0);

    gtk_notebook_append_page(GTK_NOTEBOOK(ui.notebook), tab_send, gtk_label_new("  Transmitir (Emisor)  "));

    /* --- Tab 2: Receiver --- */
    GtkWidget *tab_recv = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(tab_recv), 10);

    GtkWidget *lbl_disc = gtk_label_new("Emisores detectados en tu red LAN (clic/Enter para conectar):");
    gtk_widget_set_halign(lbl_disc, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(tab_recv), lbl_disc, FALSE, FALSE, 0);

    ui.lst_discovered = gtk_list_box_new();
    g_signal_connect(ui.lst_discovered, "row-activated", G_CALLBACK(on_discovered_activated), &ui);
    GtkWidget *scr_disc = gtk_scrolled_window_new(NULL, NULL);
    gtk_widget_set_size_request(scr_disc, -1, 90);
    gtk_container_add(GTK_CONTAINER(scr_disc), ui.lst_discovered);
    gtk_box_pack_start(GTK_BOX(tab_recv), scr_disc, FALSE, FALSE, 0);

    GtkWidget *row_ip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    ui.ent_target_ip = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ui.ent_target_ip), "IP del PC emisor (ej. 192.168.1.10)");
    gtk_entry_set_text(GTK_ENTRY(ui.ent_target_ip), ui.cfg.last_target_ip);
    ui.spn_recv_port = gtk_spin_button_new_with_range(1024, 65535, 1);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(ui.spn_recv_port), ui.cfg.audio_port);
    ui.chk_recv_mc = gtk_check_button_new_with_label("Multicast");
    g_signal_connect(ui.chk_recv_mc, "toggled", G_CALLBACK(on_mc_toggled), &ui);
    gtk_box_pack_start(GTK_BOX(row_ip), ui.ent_target_ip, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(row_ip), ui.spn_recv_port, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(row_ip), ui.chk_recv_mc, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_recv), row_ip, FALSE, FALSE, 0);

    GtkWidget *lbl_rd = gtk_label_new("Dispositivo de salida (altavoces / auriculares):");
    gtk_widget_set_halign(lbl_rd, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(tab_recv), lbl_rd, FALSE, FALSE, 0);

    GtkWidget *row_rd = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ui.cmb_recv_dev = gtk_combo_box_text_new();
    GtkWidget *btn_ref2 = gtk_button_new_with_label("↻");
    g_signal_connect(btn_ref2, "clicked", G_CALLBACK(on_refresh_devs), &ui);
    gtk_box_pack_start(GTK_BOX(row_rd), ui.cmb_recv_dev, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row_rd), btn_ref2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_recv), row_rd, FALSE, FALSE, 0);

    GtkWidget *row_lat = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(row_lat), gtk_label_new("Latencia:"), FALSE, FALSE, 0);
    ui.cmb_latency = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_latency), "Ultra baja (15 ms - Cable)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_latency), "Baja (30 ms - Recomendado)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_latency), "Equilibrada (60 ms)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ui.cmb_latency), "Estable (120 ms - Wi-Fi lento)");
    int l_idx = (ui.cfg.latency_ms <= 20) ? 0 : (ui.cfg.latency_ms <= 45 ? 1 : (ui.cfg.latency_ms <= 90 ? 2 : 3));
    gtk_combo_box_set_active(GTK_COMBO_BOX(ui.cmb_latency), l_idx);
    g_signal_connect(ui.cmb_latency, "changed", G_CALLBACK(on_latency_changed), &ui);
    ui.btn_mute = gtk_button_new_with_label("Silenciar");
    g_signal_connect(ui.btn_mute, "clicked", G_CALLBACK(on_mute_clicked), &ui);
    gtk_box_pack_start(GTK_BOX(row_lat), ui.cmb_latency, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row_lat), ui.btn_mute, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_recv), row_lat, FALSE, FALSE, 0);

    ui.btn_recv_toggle = gtk_button_new_with_label("Conectar y escuchar");
    g_signal_connect(ui.btn_recv_toggle, "clicked", G_CALLBACK(on_recv_clicked), &ui);
    gtk_box_pack_start(GTK_BOX(tab_recv), ui.btn_recv_toggle, FALSE, FALSE, 4);

    GtkWidget *row_vol = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_pack_start(GTK_BOX(row_vol), gtk_label_new("Volumen:"), FALSE, FALSE, 0);
    ui.scl_volume = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 150, 1);
    gtk_scale_set_draw_value(GTK_SCALE(ui.scl_volume), FALSE);
    gtk_range_set_value(GTK_RANGE(ui.scl_volume), ui.cfg.volume_percent);
    g_signal_connect(ui.scl_volume, "value-changed", G_CALLBACK(on_volume_changed), &ui);
    char vbuf[16];
    snprintf(vbuf, sizeof(vbuf), "%d%%", ui.cfg.volume_percent);
    ui.lbl_vol_val = gtk_label_new(vbuf);
    gtk_box_pack_start(GTK_BOX(row_vol), ui.scl_volume, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(row_vol), ui.lbl_vol_val, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(tab_recv), row_vol, FALSE, FALSE, 0);

    ui.da_vu_recv = gtk_drawing_area_new();
    gtk_widget_set_size_request(ui.da_vu_recv, -1, 30);
    g_signal_connect(ui.da_vu_recv, "draw", G_CALLBACK(on_draw_vu_recv), &ui);
    gtk_box_pack_start(GTK_BOX(tab_recv), ui.da_vu_recv, FALSE, FALSE, 0);

    ui.lbl_recv_stats = gtk_label_new("Desconectado. Selecciona un emisor o escribe su IP.");
    gtk_widget_set_halign(ui.lbl_recv_stats, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(tab_recv), ui.lbl_recv_stats, FALSE, FALSE, 0);

    gtk_notebook_append_page(GTK_NOTEBOOK(ui.notebook), tab_recv, gtk_label_new("  Recibir (Receptor)  "));

    /* Footer */
    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    ui.chk_autostart = gtk_check_button_new_with_label("Iniciar automaticamente con Linux");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(ui.chk_autostart), lns_autostart_is_enabled());
    g_signal_connect(ui.chk_autostart, "toggled", G_CALLBACK(on_autostart_toggled), &ui);
    gtk_box_pack_start(GTK_BOX(footer), ui.chk_autostart, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(root), footer, FALSE, FALSE, 0);

    refresh_devices(&ui);
    gtk_widget_show_all(ui.window);
    gtk_notebook_set_current_page(GTK_NOTEBOOK(ui.notebook), ui.is_sender_mode ? 0 : 1);
    g_signal_connect(ui.notebook, "switch-page", G_CALLBACK(on_tab_switched), &ui);
    update_buttons(&ui);

    if (start_minimized) {
        gtk_window_iconify(GTK_WINDOW(ui.window));
    }

    if (auto_start || ui.cfg.autostart_stream) {
        if (ui.is_sender_mode) toggle_sender(&ui);
        else if (ui.cfg.last_target_ip[0] || gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(ui.chk_recv_mc))) {
            toggle_receiver(&ui);
        }
    }

    g_timeout_add(50, on_ui_tick, &ui);
    gtk_main();

    save_ui_config(&ui);
    lns_sender_destroy(ui.sender);
    lns_receiver_destroy(ui.receiver);
    if (ui.discovery) lns_discovery_stop(ui.discovery);
    return 0;
}
