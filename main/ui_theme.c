#include "ui_theme.h"

static lv_style_t st_btn, st_btn_pr, st_btn_dis;
static lv_style_t st_input, st_input_focus, st_placeholder;
static lv_style_t st_ddlist, st_ddlist_sel;
static lv_style_t st_track, st_indic, st_knob;
static lv_style_t st_kb, st_kb_key, st_kb_key_ctrl, st_kb_key_pr;
static lv_style_t st_msgbox, st_scrollbar;

static void apply_cb(lv_theme_t *th, lv_obj_t *obj)
{
    LV_UNUSED(th);
    lv_obj_add_style(obj, &st_scrollbar, LV_PART_SCROLLBAR);

    if (lv_obj_has_class(obj, &lv_button_class)) {
        lv_obj_add_style(obj, &st_btn, 0);
        lv_obj_add_style(obj, &st_btn_pr, LV_STATE_PRESSED);
        lv_obj_add_style(obj, &st_btn_dis, LV_STATE_DISABLED);
    } else if (lv_obj_check_type(obj, &lv_textarea_class)) {
        lv_obj_add_style(obj, &st_input, 0);
        lv_obj_add_style(obj, &st_input_focus, LV_STATE_FOCUSED);
        lv_obj_add_style(obj, &st_placeholder, LV_PART_TEXTAREA_PLACEHOLDER);
    } else if (lv_obj_check_type(obj, &lv_dropdown_class)) {
        lv_obj_add_style(obj, &st_input, 0);
        lv_obj_add_style(obj, &st_input_focus, LV_STATE_CHECKED);
    } else if (lv_obj_check_type(obj, &lv_dropdownlist_class)) {
        lv_obj_add_style(obj, &st_ddlist, 0);
        lv_obj_add_style(obj, &st_ddlist_sel, LV_PART_SELECTED | LV_STATE_CHECKED);
        lv_obj_add_style(obj, &st_ddlist_sel, LV_PART_SELECTED | LV_STATE_PRESSED);
    } else if (lv_obj_check_type(obj, &lv_slider_class)) {
        lv_obj_add_style(obj, &st_track, 0);
        lv_obj_add_style(obj, &st_indic, LV_PART_INDICATOR);
        lv_obj_add_style(obj, &st_knob, LV_PART_KNOB);
    } else if (lv_obj_check_type(obj, &lv_switch_class)) {
        lv_obj_add_style(obj, &st_track, 0);
        lv_obj_add_style(obj, &st_indic, LV_PART_INDICATOR | LV_STATE_CHECKED);
        lv_obj_add_style(obj, &st_knob, LV_PART_KNOB);
    } else if (lv_obj_check_type(obj, &lv_keyboard_class)) {
        lv_obj_add_style(obj, &st_kb, 0);
        lv_obj_add_style(obj, &st_kb_key, LV_PART_ITEMS);
        lv_obj_add_style(obj, &st_kb_key_ctrl, LV_PART_ITEMS | LV_STATE_CHECKED);
        lv_obj_add_style(obj, &st_kb_key_pr, LV_PART_ITEMS | LV_STATE_PRESSED);
    } else if (lv_obj_check_type(obj, &lv_msgbox_class)) {
        lv_obj_add_style(obj, &st_msgbox, 0);
    }
}

void ui_theme_init(void)
{
    ui_fonts_init();
    lv_display_t *disp = lv_display_get_default();
    lv_theme_t *base = lv_theme_default_init(disp, HEX(C_ACCENT_D), HEX(C_AMBER), true, &ui_font_14);
    /* the layers existed before the theme, so they would use the built-in font without fallback */
    lv_obj_set_style_text_font(lv_layer_top(), &ui_font_14, 0);
    lv_obj_set_style_text_font(lv_layer_sys(), &ui_font_14, 0);

    lv_style_init(&st_btn);
    lv_style_set_bg_color(&st_btn, HEX(C_RAISED));
    lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_text_color(&st_btn, HEX(C_TEXT));
    lv_style_set_radius(&st_btn, 10);
    lv_style_set_shadow_width(&st_btn, 0);
    lv_style_set_border_width(&st_btn, 0);
    lv_style_set_pad_hor(&st_btn, 14);

    lv_style_init(&st_btn_pr);
    lv_style_set_bg_color(&st_btn_pr, HEX(0x2A3644));

    lv_style_init(&st_btn_dis);
    lv_style_set_opa(&st_btn_dis, LV_OPA_50);

    lv_style_init(&st_input);
    lv_style_set_bg_color(&st_input, HEX(C_INPUT));
    lv_style_set_bg_opa(&st_input, LV_OPA_COVER);
    lv_style_set_border_color(&st_input, HEX(C_BORDER));
    lv_style_set_border_width(&st_input, 1);
    lv_style_set_border_opa(&st_input, LV_OPA_COVER);
    lv_style_set_radius(&st_input, 10);
    lv_style_set_text_color(&st_input, HEX(C_TEXT));
    lv_style_set_pad_hor(&st_input, 12);
    lv_style_set_pad_ver(&st_input, 9);
    lv_style_set_outline_width(&st_input, 0);

    lv_style_init(&st_input_focus);
    lv_style_set_border_color(&st_input_focus, HEX(C_ACCENT));

    lv_style_init(&st_placeholder);
    lv_style_set_text_color(&st_placeholder, HEX(C_DIM));

    lv_style_init(&st_ddlist);
    lv_style_set_bg_color(&st_ddlist, HEX(C_RAISED));
    lv_style_set_border_color(&st_ddlist, HEX(C_BORDER));
    lv_style_set_border_width(&st_ddlist, 1);
    lv_style_set_radius(&st_ddlist, 10);
    lv_style_set_text_color(&st_ddlist, HEX(C_TEXT));
    lv_style_set_shadow_width(&st_ddlist, 24);
    lv_style_set_shadow_color(&st_ddlist, lv_color_black());
    lv_style_set_shadow_opa(&st_ddlist, LV_OPA_60);

    lv_style_init(&st_ddlist_sel);
    lv_style_set_bg_color(&st_ddlist_sel, HEX(C_ACCENT_D));
    lv_style_set_bg_opa(&st_ddlist_sel, LV_OPA_COVER);
    lv_style_set_text_color(&st_ddlist_sel, lv_color_white());

    lv_style_init(&st_track);
    lv_style_set_bg_color(&st_track, HEX(C_BORDER));
    lv_style_set_bg_opa(&st_track, LV_OPA_COVER);
    lv_style_set_radius(&st_track, LV_RADIUS_CIRCLE);
    lv_style_set_outline_width(&st_track, 0);

    lv_style_init(&st_indic);
    lv_style_set_bg_color(&st_indic, HEX(C_ACCENT_D));
    lv_style_set_bg_grad_color(&st_indic, HEX(C_ACCENT));
    lv_style_set_bg_grad_dir(&st_indic, LV_GRAD_DIR_HOR);
    lv_style_set_bg_opa(&st_indic, LV_OPA_COVER);
    lv_style_set_radius(&st_indic, LV_RADIUS_CIRCLE);

    lv_style_init(&st_knob);
    lv_style_set_bg_color(&st_knob, lv_color_white());
    lv_style_set_bg_opa(&st_knob, LV_OPA_COVER);
    lv_style_set_shadow_width(&st_knob, 0);
    lv_style_set_outline_width(&st_knob, 0);
    lv_style_set_radius(&st_knob, LV_RADIUS_CIRCLE);

    lv_style_init(&st_kb);
    lv_style_set_bg_color(&st_kb, HEX(C_SIDEBAR));
    lv_style_set_bg_opa(&st_kb, LV_OPA_COVER);
    lv_style_set_border_side(&st_kb, LV_BORDER_SIDE_TOP);
    lv_style_set_border_color(&st_kb, HEX(C_BORDER));
    lv_style_set_border_width(&st_kb, 1);
    lv_style_set_pad_all(&st_kb, 6);
    lv_style_set_pad_gap(&st_kb, 5);

    lv_style_init(&st_kb_key);
    lv_style_set_bg_color(&st_kb_key, HEX(C_RAISED));
    lv_style_set_bg_opa(&st_kb_key, LV_OPA_COVER);
    lv_style_set_text_color(&st_kb_key, HEX(C_TEXT));
    lv_style_set_radius(&st_kb_key, 8);
    lv_style_set_shadow_width(&st_kb_key, 0);
    lv_style_set_border_width(&st_kb_key, 0);

    lv_style_init(&st_kb_key_ctrl);
    lv_style_set_bg_color(&st_kb_key_ctrl, HEX(0x2A3644));
    lv_style_set_text_color(&st_kb_key_ctrl, HEX(C_ACCENT));

    lv_style_init(&st_kb_key_pr);
    lv_style_set_bg_color(&st_kb_key_pr, HEX(C_ACCENT_D));
    lv_style_set_text_color(&st_kb_key_pr, lv_color_white());

    lv_style_init(&st_msgbox);
    lv_style_set_bg_color(&st_msgbox, HEX(C_RAISED));
    lv_style_set_border_color(&st_msgbox, HEX(C_BORDER));
    lv_style_set_border_width(&st_msgbox, 1);
    lv_style_set_radius(&st_msgbox, 14);
    lv_style_set_shadow_width(&st_msgbox, 30);
    lv_style_set_shadow_color(&st_msgbox, lv_color_black());
    lv_style_set_shadow_opa(&st_msgbox, LV_OPA_70);

    lv_style_init(&st_scrollbar);
    lv_style_set_bg_color(&st_scrollbar, HEX(0x3A4757));
    lv_style_set_width(&st_scrollbar, 4);
    lv_style_set_pad_right(&st_scrollbar, 3);

    lv_theme_t *th = lv_theme_create();
    lv_theme_copy(th, base);
    lv_theme_set_parent(th, base);
    lv_theme_set_apply_cb(th, apply_cb);
    lv_display_set_theme(disp, th);
}

void ui_btn_primary(lv_obj_t *btn)
{
    lv_obj_set_style_bg_color(btn, HEX(C_ACCENT_D), 0);
    lv_obj_set_style_bg_color(btn, HEX(0x0369A1), LV_STATE_PRESSED);
    lv_obj_set_style_text_color(btn, lv_color_white(), 0);
}

void ui_btn_danger(lv_obj_t *btn)
{
    lv_obj_set_style_bg_color(btn, HEX(0x7F1D1D), 0);
    lv_obj_set_style_bg_color(btn, HEX(0x991B1B), LV_STATE_PRESSED);
    lv_obj_set_style_text_color(btn, HEX(0xFECACA), 0);
}

lv_obj_t *ui_card(lv_obj_t *parent)
{
    lv_obj_t *c = lv_obj_create(parent);
    lv_obj_remove_style_all(c);
    lv_obj_set_style_bg_color(c, HEX(C_CARD), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_border_color(c, HEX(0x1E2833), 0);
    lv_obj_set_style_border_width(c, 1, 0);
    lv_obj_set_scrollable(c, false);
    return c;
}
