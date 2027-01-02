/* Guarded full-menu touch prototype:
 * - Main menu (PAS_MenuListTab): tap tabs, page dots, rows (1st=select, 2nd=enter),
 *   plus horizontal swipe left/right for next/prev page.
 * - Popup menu (PAS_MenuListPopup): tap row to apply+close, vertical swipe to scroll,
 *   tap outside popup panel to cancel/close.
 * SMOD v1 build: linked into owned /libObj.so RX padding at 0x0700d708; state at 0x07143920.
 * SMOD v2 build (-DMT_SMOD_V2): position-independent; the state lives in the loader-allocated
 * bss after the code (__smod_bss, see tools/native_camera/mlv2/mod_v2.ld) and mt_life()
 * initializes it after the hooks are applied and clears it before they are reverted.
 */
#include <stdint.h>

#define MT_FULL_MAGIC 0x4d544632u /* "MTF2" */
#define MT_FULL_VERSION 2u
#ifndef MT_SMOD_V2
#define MT_SYSTEM_ADDR 0x956f0u
#define MT_STATE_ADDR 0x7143920u
#endif
#define MT_EVENT_CAP 16u

#define MT_ACT_NONE 0u
#define MT_ACT_TAB 1u
#define MT_ACT_PAGE 2u
#define MT_ACT_ROW_SELECT 3u
#define MT_ACT_ROW_ENTER 4u
#define MT_ACT_SWIPE_PAGE 5u
#define MT_ACT_POPUP_SELECT 6u
#define MT_ACT_POPUP_SCROLL 7u
#define MT_ACT_POPUP_CANCEL 8u

#ifndef MT_MAX_TABS
#define MT_MAX_TABS 6u /* Mod Loader build: -DMT_MAX_TABS=7u (injected Mods tab) */
#endif
#define MT_MAX_PAGES 15u
#define MT_MAX_ROWS 6u

/* Reference-layout addresses (relocated at load time via RLC1 /proc/self/maps). */
#ifdef MT_UNIVERSAL
#define MT_TARGET_COUNT 7u
#define MT_FLAG_POPUP_BY_KEYS (1u << 0)
#define MT_FLAG_NAV_BY_KEYS   (1u << 1)
#define MT_FLAG_HAS_TP_SET    (1u << 2)
#define MT_FLAG_EVMGR_DIRECT  (1u << 3)
#define MT_FLAG_VT_RANGE      (1u << 4)
#define MT_FLAG_TAB_7M3       (1u << 5)

extern uint32_t mt_base_libobj __attribute__((visibility("hidden")));
extern uint32_t mt_base_viewu2 __attribute__((visibility("hidden")));
extern uint32_t mt_base_caution __attribute__((visibility("hidden")));

struct mt_target_desc {
    uint32_t flags;
    uint16_t key_enter_lo;
    uint16_t key_menu_lo;
    uint16_t key_up_lo;
    uint16_t key_down_lo;
    uint16_t key_right_lo;
    uint16_t key_left_lo;
    uint32_t off_sys_get_inst;
    uint32_t off_get_pos;
    uint32_t off_wgt_lookup;
    uint32_t off_wgt_is_hit;
    uint32_t off_wgt_inh_mode;
    uint32_t off_view_mgr_slot;
    uint32_t off_evmgr_slot;
    uint32_t off_op_new;
    uint32_t off_ev_ctor;
    uint32_t off_evmgr_push;
    uint32_t off_vt_menu_tab;
    uint32_t off_vt_view_setting;
    uint32_t off_menu_binding;
    uint32_t off_menu_refresh;
    uint32_t off_menu_main_state;
    uint32_t off_menu_enter_sel;
    uint32_t off_popup_open;
    uint32_t off_popup_cancel;
    uint32_t off_popup_up;
    uint32_t off_popup_down;
    uint32_t off_popup_set_row;
    uint32_t off_popup_confirm;
    uint32_t off_popup_apply;
    uint32_t off_vt_setting_node;
    uint32_t off_node_sel_index;
    uint32_t off_node_idx_child;
    uint32_t off_node_set_sel_idx;
};

static const struct mt_target_desc mt_targets[MT_TARGET_COUNT] = {
    {
        /* ilce_6400 */
        .flags = 0u,
        .key_enter_lo = 0x0052u, .key_menu_lo = 0x0102u, .key_up_lo = 0x0000u, .key_down_lo = 0x0000u, .key_right_lo = 0x0000u, .key_left_lo = 0x0000u,
        .off_sys_get_inst = 0x5f0d31u,
        .off_get_pos = 0x5f1019u,
        .off_wgt_lookup = 0x5ca7dfu,
        .off_wgt_is_hit = 0x5ed081u,
        .off_wgt_inh_mode = 0x606815u,
        .off_view_mgr_slot = 0x14257ecu,
        .off_evmgr_slot = 0x1371984u,
        .off_op_new = 0xfd974u,
        .off_ev_ctor = 0xfce20u,
        .off_evmgr_push = 0x100d5du,
        .off_vt_menu_tab = 0x9391d0u,
        .off_vt_view_setting = 0x8e2270u,
        .off_menu_binding = 0x5ab431u,
        .off_menu_refresh = 0x5ac111u,
        .off_menu_main_state = 0x5aa535u,
        .off_menu_enter_sel = 0x5ac045u,
        .off_popup_open = 0x5afb61u,
        .off_popup_cancel = 0x5ab84du,
        .off_popup_up = 0x5ab34du,
        .off_popup_down = 0x5ab377u,
        .off_popup_set_row = 0x5b0f11u,
        .off_popup_confirm = 0x5b038bu,
        .off_popup_apply = 0x212ca5u,
        .off_vt_setting_node = 0xab93e8u,
        .off_node_sel_index = 0x7c6c17u,
        .off_node_idx_child = 0x7c6bc7u,
        .off_node_set_sel_idx = 0x7c70dbu,
    },
    {
        /* ilce_6400_8257 */
        .flags = MT_FLAG_EVMGR_DIRECT,
        .key_enter_lo = 0x0052u, .key_menu_lo = 0x0102u, .key_up_lo = 0x0000u, .key_down_lo = 0x0000u, .key_right_lo = 0x0000u, .key_left_lo = 0x0000u,
        .off_sys_get_inst = 0x5f0da9u,
        .off_get_pos = 0x5f1091u,
        .off_wgt_lookup = 0x5ca857u,
        .off_wgt_is_hit = 0x5ed0f9u,
        .off_wgt_inh_mode = 0x60688du,
        .off_view_mgr_slot = 0x1424eacu,
        .off_evmgr_slot = 0x1424d70u,
        .off_op_new = 0xfd974u,
        .off_ev_ctor = 0x840fedu,
        .off_evmgr_push = 0x842599u,
        .off_vt_menu_tab = 0x9391d0u,
        .off_vt_view_setting = 0x8e2270u,
        .off_menu_binding = 0x5ab431u,
        .off_menu_refresh = 0x5ac111u,
        .off_menu_main_state = 0x5aa535u,
        .off_menu_enter_sel = 0x5ac045u,
        .off_popup_open = 0x5afb61u,
        .off_popup_cancel = 0x5ab84du,
        .off_popup_up = 0x5ab34du,
        .off_popup_down = 0x5ab377u,
        .off_popup_set_row = 0x5b0f11u,
        .off_popup_confirm = 0x5b038bu,
        .off_popup_apply = 0x212ca5u,
        .off_vt_setting_node = 0xab9400u,
        .off_node_sel_index = 0x7c6c17u,
        .off_node_idx_child = 0x7c6bc7u,
        .off_node_set_sel_idx = 0x7c70dbu,
    },
    {
        /* ilce_6400a */
        .flags = 0u,
        .key_enter_lo = 0x0052u, .key_menu_lo = 0x0102u, .key_up_lo = 0x0000u, .key_down_lo = 0x0000u, .key_right_lo = 0x0000u, .key_left_lo = 0x0000u,
        .off_sys_get_inst = 0x5d7e7du,
        .off_get_pos = 0x5d8165u,
        .off_wgt_lookup = 0x5b2e1bu,
        .off_wgt_is_hit = 0x5d41cdu,
        .off_wgt_inh_mode = 0x5d4a69u,
        .off_view_mgr_slot = 0x1405a98u,
        .off_evmgr_slot = 0x1357874u,
        .off_op_new = 0xfb48cu,
        .off_ev_ctor = 0xfa938u,
        .off_evmgr_push = 0x836c49u,
        .off_vt_menu_tab = 0x93a5b8u,
        .off_vt_view_setting = 0x8e3860u,
        .off_menu_binding = 0x5af681u,
        .off_menu_refresh = 0x5b0361u,
        .off_menu_main_state = 0x5ae785u,
        .off_menu_enter_sel = 0x5b0295u,
        .off_popup_open = 0x5b3db1u,
        .off_popup_cancel = 0x5afa9du,
        .off_popup_up = 0x5af59du,
        .off_popup_down = 0x5af5c7u,
        .off_popup_set_row = 0x5b5161u,
        .off_popup_confirm = 0x5b45dbu,
        .off_popup_apply = 0x2156adu,
        .off_vt_setting_node = 0xab9428u,
        .off_node_sel_index = 0x7c6c03u,
        .off_node_idx_child = 0x7c6ba7u,
        .off_node_set_sel_idx = 0x7c70c7u,
    },
    {
        /* ilce_7c_203 */
        .flags = MT_FLAG_POPUP_BY_KEYS | MT_FLAG_NAV_BY_KEYS | MT_FLAG_HAS_TP_SET | MT_FLAG_VT_RANGE | MT_FLAG_EVMGR_DIRECT,
        .key_enter_lo = 0x0042u, .key_menu_lo = 0x00f2u, .key_up_lo = 0x0052u, .key_down_lo = 0x0062u, .key_right_lo = 0x0072u, .key_left_lo = 0x0082u,
        .off_sys_get_inst = 0x617025u,
        .off_get_pos = 0x61730du,
        .off_wgt_lookup = 0x5f05efu,
        .off_wgt_is_hit = 0x613375u,
        .off_wgt_inh_mode = 0x613c11u,
        .off_view_mgr_slot = 0x148d34cu,
        .off_evmgr_slot = 0x148d210u,
        .off_op_new = 0x108c44u,
        .off_ev_ctor = 0x8a02e9u,
        .off_evmgr_push = 0x8a1895u,
        .off_vt_menu_tab = 0xb72540u,
        .off_vt_view_setting = 0xb15570u,
        .off_menu_binding = 0x80090du,
        .off_menu_refresh = 0x801689u,
        .off_menu_main_state = 0x7ff9d5u,
        .off_menu_enter_sel = 0x8015bdu,
        .off_popup_open = 0x7e8fc1u,
        .off_popup_cancel = 0x800db9u,
        .off_popup_up = 0x800827u,
        .off_popup_down = 0x800851u,
        .off_popup_set_row = 0x7ea371u,
        .off_popup_confirm = 0x7e97ebu,
        .off_popup_apply = 0x2ebc21u,
        .off_vt_setting_node = 0xea8fd8u,
        .off_node_sel_index = 0xac7529u,
        .off_node_idx_child = 0xac74cdu,
        .off_node_set_sel_idx = 0xac79edu,
    },
    {
        /* ilce_7m3 */
        .flags = MT_FLAG_POPUP_BY_KEYS | MT_FLAG_NAV_BY_KEYS | MT_FLAG_HAS_TP_SET | MT_FLAG_VT_RANGE | MT_FLAG_EVMGR_DIRECT | MT_FLAG_TAB_7M3,
        .key_enter_lo = 0x0062u, .key_menu_lo = 0x0112u, .key_up_lo = 0x0072u, .key_down_lo = 0x0082u, .key_right_lo = 0x0092u, .key_left_lo = 0x00a2u,
        .off_sys_get_inst = 0x5e5dc1u,
        .off_get_pos = 0x5e60a9u,
        .off_wgt_lookup = 0x5bc42fu,
        .off_wgt_is_hit = 0x5e2111u,
        .off_wgt_inh_mode = 0x5e29adu,
        .off_view_mgr_slot = 0x13289f4u,
        .off_evmgr_slot = 0x13288b8u,
        .off_op_new = 0x100a54u,
        .off_ev_ctor = 0x8629ddu,
        .off_evmgr_push = 0x863f89u,
        .off_vt_menu_tab = 0x8d5498u,
        .off_vt_view_setting = 0x87b600u,
        .off_menu_binding = 0x582661u,
        .off_menu_refresh = 0x58308du,
        .off_menu_main_state = 0x581779u,
        .off_menu_enter_sel = 0x582fd1u,
        .off_popup_open = 0x54ec61u,
        .off_popup_cancel = 0x58207fu,
        .off_popup_up = 0x58257bu,
        .off_popup_down = 0x5825a5u,
        .off_popup_set_row = 0x57ffe9u,
        .off_popup_confirm = 0x57f473u,
        .off_popup_apply = 0x21f1d5u,
        .off_vt_setting_node = 0x918ec8u,
        .off_node_sel_index = 0x682995u,
        .off_node_idx_child = 0x682939u,
        .off_node_set_sel_idx = 0x682e59u,
    },
    {
        /* ilce_7rm4a */
        .flags = MT_FLAG_EVMGR_DIRECT,
        .key_enter_lo = 0x0052u, .key_menu_lo = 0x0102u, .key_up_lo = 0x0000u, .key_down_lo = 0x0000u, .key_right_lo = 0x0000u, .key_left_lo = 0x0000u,
        .off_sys_get_inst = 0x624ecdu,
        .off_get_pos = 0x6251b5u,
        .off_wgt_lookup = 0x5fd38fu,
        .off_wgt_is_hit = 0x62121du,
        .off_wgt_inh_mode = 0x63a9b5u,
        .off_view_mgr_slot = 0x1471284u,
        .off_evmgr_slot = 0x1471148u,
        .off_op_new = 0x109cb0u,
        .off_ev_ctor = 0x8acc2du,
        .off_evmgr_push = 0x8ae1d9u,
        .off_vt_menu_tab = 0xa52470u,
        .off_vt_view_setting = 0x9fa3a0u,
        .off_menu_binding = 0x6e2031u,
        .off_menu_refresh = 0x6e2db9u,
        .off_menu_main_state = 0x6e10f9u,
        .off_menu_enter_sel = 0x6e2cedu,
        .off_popup_open = 0x6e7f41u,
        .off_popup_cancel = 0x6e24e5u,
        .off_popup_up = 0x6e1f4bu,
        .off_popup_down = 0x6e1f75u,
        .off_popup_set_row = 0x6e92f1u,
        .off_popup_confirm = 0x6e876bu,
        .off_popup_apply = 0x27d8e9u,
        .off_vt_setting_node = 0xde8a70u,
        .off_node_sel_index = 0xa324f9u,
        .off_node_idx_child = 0xa324a9u,
        .off_node_set_sel_idx = 0xa329bdu,
    },
    {
        /* ilce_7rm4 */
        .flags = MT_FLAG_EVMGR_DIRECT,
        .key_enter_lo = 0x0052u, .key_menu_lo = 0x0102u, .key_up_lo = 0x0000u, .key_down_lo = 0x0000u, .key_right_lo = 0x0000u, .key_left_lo = 0x0000u,
        .off_sys_get_inst = 0x6240cdu,
        .off_get_pos = 0x6243b5u,
        .off_wgt_lookup = 0x5fe363u,
        .off_wgt_is_hit = 0x62041du,
        .off_wgt_inh_mode = 0x639bb5u,
        .off_view_mgr_slot = 0x145ee54u,
        .off_evmgr_slot = 0x145ed18u,
        .off_op_new = 0x108d58u,
        .off_ev_ctor = 0x89b145u,
        .off_evmgr_push = 0x89c6f1u,
        .off_vt_menu_tab = 0xa4b730u,
        .off_vt_view_setting = 0x9f35d8u,
        .off_menu_binding = 0x6d7801u,
        .off_menu_refresh = 0x6d8589u,
        .off_menu_main_state = 0x6d68c9u,
        .off_menu_enter_sel = 0x6d84bdu,
        .off_popup_open = 0x6dd711u,
        .off_popup_cancel = 0x6d7cb5u,
        .off_popup_up = 0x6d771bu,
        .off_popup_down = 0x6d7745u,
        .off_popup_set_row = 0x6deac1u,
        .off_popup_confirm = 0x6ddf3bu,
        .off_popup_apply = 0x27a1e9u,
        .off_vt_setting_node = 0xde8a70u,
        .off_node_sel_index = 0xa32025u,
        .off_node_idx_child = 0xa31fd5u,
        .off_node_set_sel_idx = 0xa324e9u,
    }
};

static inline const struct mt_target_desc *mt_tgt(void);
static inline uint32_t mt_libobj(uint32_t off) { return mt_base_libobj + off; }
static inline uint32_t mt_viewu2(uint32_t off) { return mt_base_viewu2 + off; }
static inline uint32_t mt_caution(uint32_t off) { return mt_base_caution + off; }

#define MT_SYS_GET_INST      mt_libobj(mt_tgt()->off_sys_get_inst)
#define MT_GET_POS           mt_libobj(mt_tgt()->off_get_pos)
#define MT_WGT_LOOKUP        mt_libobj(mt_tgt()->off_wgt_lookup)
#define MT_WGT_IS_HIT        mt_libobj(mt_tgt()->off_wgt_is_hit)
#define MT_WGT_INH_MODE      mt_libobj(mt_tgt()->off_wgt_inh_mode)
#define MT_VIEW_MGR_SLOT     mt_libobj(mt_tgt()->off_view_mgr_slot)
#define MT_EVMGR_SLOT        mt_libobj(mt_tgt()->off_evmgr_slot)
#define MT_OP_NEW            mt_libobj(mt_tgt()->off_op_new)
#define MT_EV_CTOR           mt_libobj(mt_tgt()->off_ev_ctor)
#define MT_EVMGR_PUSH        mt_libobj(mt_tgt()->off_evmgr_push)
#define MT_VT_MENU_TAB       mt_viewu2(mt_tgt()->off_vt_menu_tab)
#define MT_VT_VIEW_SETTING   mt_viewu2(mt_tgt()->off_vt_view_setting)
#define MT_MENU_BINDING      mt_viewu2(mt_tgt()->off_menu_binding)
#define MT_MENU_REFRESH      mt_viewu2(mt_tgt()->off_menu_refresh)
#define MT_MENU_MAIN_STATE   mt_viewu2(mt_tgt()->off_menu_main_state)
#define MT_MENU_ENTER_SEL    mt_viewu2(mt_tgt()->off_menu_enter_sel)
#define MT_POPUP_OPEN        mt_viewu2(mt_tgt()->off_popup_open)
#define MT_POPUP_CANCEL      mt_viewu2(mt_tgt()->off_popup_cancel)
#define MT_POPUP_UP          mt_viewu2(mt_tgt()->off_popup_up)
#define MT_POPUP_DOWN        mt_viewu2(mt_tgt()->off_popup_down)
#define MT_POPUP_SET_ROW     mt_viewu2(mt_tgt()->off_popup_set_row)
#define MT_POPUP_CONFIRM     mt_viewu2(mt_tgt()->off_popup_confirm)
#define MT_POPUP_APPLY       mt_viewu2(mt_tgt()->off_popup_apply)
#define MT_VT_SETTING_NODE   mt_caution(mt_tgt()->off_vt_setting_node)
#define MT_NODE_SEL_INDEX    mt_caution(mt_tgt()->off_node_sel_index)
#define MT_NODE_IDX_CHILD    mt_caution(mt_tgt()->off_node_idx_child)
#define MT_NODE_SET_SEL_IDX  mt_caution(mt_tgt()->off_node_set_sel_idx)
#define MT_KEY_ENTER_LO      (mt_tgt()->key_enter_lo)
#define MT_KEY_MENU_LO       (mt_tgt()->key_menu_lo)
#define MT_KEY_UP_LO         (mt_tgt()->key_up_lo)
#define MT_KEY_DOWN_LO       (mt_tgt()->key_down_lo)
#define MT_KEY_RIGHT_LO      (mt_tgt()->key_right_lo)
#define MT_KEY_LEFT_LO       (mt_tgt()->key_left_lo)
#define MT_HAS_FLAG(f)       ((mt_tgt()->flags & (f)) != 0u)
#define MT_TAB_POPUP         (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0xf7c8u : 0xfb20u)
#define MT_TAB_ROOT          (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x181acu : 0x186acu)
#define MT_TAB_BOXES         (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x0b80u : 0x0b9cu)
#define MT_TAB_BAR_FOCUS     (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x01bcu : 0x01d8u)
#define MT_TAB_ROW           (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x01dcu : 0x01f8u)
#define MT_TAB_POPUP_ROW     (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x01e0u : 0x01fcu)
#define MT_TAB_PAGE_DOTS     (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x161b4u : 0x166b4u)
#define MT_TAB_ROWS          (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x9298u : 0x9350u)
#define MT_TAB_ROW_STRIDE    (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x10a8u : 0x1118u)
#define MT_POPUP_PNODE       (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x6310u : 0x6490u)
#define MT_POPUP_VIS_CNT     (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x6300u : 0x6480u)
#define MT_POPUP_TOP         (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x630cu : 0x648cu)
#define MT_POPUP_CUR_ROW     (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x630du : 0x648du)
#define MT_POPUP_ROW1        (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x1050u : 0x1070u)
#define MT_POPUP_ROW1_STRIDE (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x0370u : 0x0398u)
#define MT_POPUP_ROW2        (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x3578u : 0x36a8u)
#define MT_POPUP_PANEL       (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x02f8u : 0x064cu)
#define MT_POPUP_TITLE       (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x5f80u : 0x60d8u)
#define MT_POPUP_BOX_EXTRA   (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x5ad4u : 0x5c04u)
#define MT_POPUP_SCROLLBAR   (MT_HAS_FLAG(MT_FLAG_TAB_7M3) ? 0x2670u : 0x2780u)
#elif defined(TARGET_ILCE6400A)
#define MT_SYS_GET_INST      0x06599e7du
#define MT_GET_POS           0x0659a165u
#define MT_WGT_LOOKUP        0x06574e1bu
#define MT_WGT_IS_HIT        0x065961cdu
#define MT_WGT_INH_MODE      0x06596a69u
#define MT_VIEW_MGR_SLOT     0x073c7a98u
#define MT_EVMGR_SLOT        0x07319874u
#define MT_OP_NEW            0x060bd48cu
#define MT_EV_CTOR           0x060bc938u
#define MT_EVMGR_PUSH        0x067f8c49u
#define MT_VT_MENU_TAB       0x138805b8u
#define MT_VT_VIEW_SETTING   0x13829860u
#define MT_MENU_BINDING      0x134f5681u
#define MT_MENU_REFRESH      0x134f6361u
#define MT_MENU_MAIN_STATE   0x134f4785u
#define MT_MENU_ENTER_SEL    0x134f6295u
#define MT_POPUP_OPEN        0x134f9db1u
#define MT_POPUP_CANCEL      0x134f5a9du
#define MT_POPUP_UP          0x134f559du
#define MT_POPUP_DOWN        0x134f55c7u
#define MT_POPUP_SET_ROW     0x134fb161u
#define MT_POPUP_CONFIRM     0x134fa5dbu
#define MT_POPUP_APPLY       0x1315b6adu
#define MT_VT_SETTING_NODE   0x14579428u
#define MT_NODE_SEL_INDEX    0x14286c03u
#define MT_NODE_IDX_CHILD    0x14286ba7u
#define MT_NODE_SET_SEL_IDX  0x142870c7u
#elif defined(TARGET_ILCE6400_8257)
/* Official retail ILCE-6400 FW 2.00 (Sony CE Linux 8.2.5.7, libObj.so 20,860,436 B). */
#define MT_SYS_GET_INST      0x06308da9u
#define MT_GET_POS           0x06309091u
#define MT_WGT_LOOKUP        0x062e2857u
#define MT_WGT_IS_HIT        0x063050f9u
#define MT_WGT_INH_MODE      0x0631e88du
#define MT_VIEW_MGR_SLOT     0x0713ceacu
#define MT_EVMGR_SLOT        0x0713cd70u
#define MT_OP_NEW            0x05e15974u
#define MT_EV_CTOR           0x06558fedu
#define MT_EVMGR_PUSH        0x0655a599u
#define MT_VT_MENU_TAB       0x15f1f1d0u
#define MT_VT_VIEW_SETTING   0x15ec8270u
#define MT_MENU_BINDING      0x15b91431u
#define MT_MENU_REFRESH      0x15b92111u
#define MT_MENU_MAIN_STATE   0x15b90535u
#define MT_MENU_ENTER_SEL    0x15b92045u
#define MT_POPUP_OPEN        0x15b95b61u
#define MT_POPUP_CANCEL      0x15b9184du
#define MT_POPUP_UP          0x15b9134du
#define MT_POPUP_DOWN        0x15b91377u
#define MT_POPUP_SET_ROW     0x15b96f11u
#define MT_POPUP_CONFIRM     0x15b9638bu
#define MT_POPUP_APPLY       0x157f8ca5u
#define MT_VT_SETTING_NODE   0x16c18400u
#define MT_NODE_SEL_INDEX    0x16925c17u
#define MT_NODE_IDX_CHILD    0x16925bc7u
#define MT_NODE_SET_SEL_IDX  0x169260dbu
#elif defined(TARGET_ILCE7RM4)
/* ILCE-7RM4 1.20 in reference_layout_ilce7rm4.txt (libObj.so 0x0614e000, viewUnified2.so 0x1403a000,
 * CautionConfig.so 0x16000000), E2600001. */
#define MT_SYS_GET_INST      0x067720cdu
#define MT_GET_POS           0x067723b5u
#define MT_WGT_LOOKUP        0x0674c363u
#define MT_WGT_IS_HIT        0x0676e41du
#define MT_WGT_INH_MODE      0x06787bb5u
#define MT_VIEW_MGR_SLOT     0x075ace54u
#define MT_EVMGR_SLOT        0x075acd18u
#define MT_OP_NEW            0x06256d58u
#define MT_EV_CTOR           0x069e9145u
#define MT_EVMGR_PUSH        0x069ea6f1u
#define MT_VT_MENU_TAB       0x14a85730u
#define MT_VT_VIEW_SETTING   0x14a2d5d8u
#define MT_MENU_BINDING      0x14711801u
#define MT_MENU_REFRESH      0x14712589u
#define MT_MENU_MAIN_STATE   0x147108c9u
#define MT_MENU_ENTER_SEL    0x147124bdu
#define MT_POPUP_OPEN        0x14717711u
#define MT_POPUP_CANCEL      0x14711cb5u
#define MT_POPUP_UP          0x1471171bu
#define MT_POPUP_DOWN        0x14711745u
#define MT_POPUP_SET_ROW     0x14718ac1u
#define MT_POPUP_CONFIRM     0x14717f3bu
#define MT_POPUP_APPLY       0x142b41e9u
#define MT_VT_SETTING_NODE   0x16de8a70u
#define MT_NODE_SEL_INDEX    0x16a32025u
#define MT_NODE_IDX_CHILD    0x16a31fd5u
#define MT_NODE_SET_SEL_IDX  0x16a324e9u
#elif defined(TARGET_ILCE7RM4A)
/* ILCE-7RM4A 1.13 in reference_layout_ilce7rm4a.txt (libObj.so 0x0614e000, viewUnified2.so 0x1403a000,
 * CautionConfig.so 0x14c71000), E0829. libObj: .dynsym names of the 8.2.5.7 functions (getInhibitMode by a
 * unique 24-byte match), g_pEvtMgr / pViewManager .bss, _Znwj ARM PLT entry. viewUnified2: PAS_MenuListTab
 * functions instruction-identical to 8.2.5.7 apart from call targets (+0x136bc4..+0x136ca8), the popup functions
 * +0x1383e0, the ViewSettingMenu apply at the same call site of the same dispatcher, both vtables by RTTI name.
 * CautionConfig: CmnViewSettingNode .dynsym (vtable = _ZTV18CmnViewSettingNode + 8). */
#define MT_SYS_GET_INST      0x06772ecdu
#define MT_GET_POS           0x067731b5u
#define MT_WGT_LOOKUP        0x0674b38fu
#define MT_WGT_IS_HIT        0x0676f21du
#define MT_WGT_INH_MODE      0x067889b5u
#define MT_VIEW_MGR_SLOT     0x075bf284u
#define MT_EVMGR_SLOT        0x075bf148u
#define MT_OP_NEW            0x06257cb0u
#define MT_EV_CTOR           0x069fac2du
#define MT_EVMGR_PUSH        0x069fc1d9u
#define MT_VT_MENU_TAB       0x14a8c470u
#define MT_VT_VIEW_SETTING   0x14a343a0u
#define MT_MENU_BINDING      0x1471c031u
#define MT_MENU_REFRESH      0x1471cdb9u
#define MT_MENU_MAIN_STATE   0x1471b0f9u
#define MT_MENU_ENTER_SEL    0x1471ccedu
#define MT_POPUP_OPEN        0x14721f41u
#define MT_POPUP_CANCEL      0x1471c4e5u
#define MT_POPUP_UP          0x1471bf4bu
#define MT_POPUP_DOWN        0x1471bf75u
#define MT_POPUP_SET_ROW     0x147232f1u
#define MT_POPUP_CONFIRM     0x1472276bu
#define MT_POPUP_APPLY       0x142b78e9u
#define MT_VT_SETTING_NODE   0x15a59a70u
#define MT_NODE_SEL_INDEX    0x156a34f9u
#define MT_NODE_IDX_CHILD    0x156a34a9u
#define MT_NODE_SET_SEL_IDX  0x156a39bdu
#elif defined(TARGET_ILCE7M3)
/* ILCE-7M3 FW 4.04 (reference_layout_ilce7m3.txt). */
#define MT_SYS_GET_INST      0x068a5dc1u
#define MT_GET_POS           0x068a60a9u
#define MT_WGT_LOOKUP        0x0687c42fu
#define MT_WGT_IS_HIT        0x068a2111u
#define MT_WGT_INH_MODE      0x068a29adu
#define MT_VIEW_MGR_SLOT     0x075e89f4u
#define MT_EVMGR_SLOT        0x075e88b8u
#define MT_OP_NEW            0x063c0a54u
#define MT_EV_CTOR           0x06b229ddu
#define MT_EVMGR_PUSH        0x06b23f89u
#define MT_VT_MENU_TAB       0x14c41498u /* PAS_MenuListTab vtable (viewUnified2 +0x8d5498); was PAS_MenuListPopup */
#define MT_VT_VIEW_SETTING   0x14be7600u /* ViewSettingMenu primary vtable (viewUnified2 +0x87b600) */
#define MT_MENU_BINDING      0x148ee661u
#define MT_MENU_REFRESH      0x148ef08du
#define MT_MENU_MAIN_STATE   0x148ed779u
#define MT_MENU_ENTER_SEL    0x148eefd1u
#define MT_POPUP_OPEN        0x148bac61u
#define MT_POPUP_CANCEL      0x148ee07fu
#define MT_POPUP_UP          0x148ee57bu
#define MT_POPUP_DOWN        0x148ee5a5u
#define MT_POPUP_SET_ROW     0x148ebfe9u
#define MT_POPUP_CONFIRM     0x148eb473u
#define MT_POPUP_APPLY       0x1458b1d5u
/* 4.04 key events (viewUnified2 key list {code, base, 0x7FFFFFFE} joined with the libObj KEY_TACT_* names):
 * KEY_TACT_ENTER 0x1AC -> base 0x15010060, KEY_TACT_MENU 0x1AB -> base 0x15010110. Press = base + 2.
 * The ILCE-6400 ids differ: 0x15010052 is KEY_TACT_STARTSTOP (MOVIE) on this body. */
#define MT_KEY_ENTER_LO      0x0062u
#define MT_KEY_MENU_LO       0x0112u
#define MT_KEY_UP_LO         0x0072u /* KEY_TACT_UP 0x003 -> base 0x15010070 */
#define MT_KEY_DOWN_LO       0x0082u /* KEY_TACT_DOWN 0x030 -> base 0x15010080 */
#define MT_POPUP_BY_KEYS     1
#define MT_NAV_BY_KEYS       1  /* rows/pages/tabs move with UP/DOWN/LEFT/RIGHT events, so Sony re-evaluates grey-out */
#define MT_KEY_RIGHT_LO      0x0092u /* KEY_TACT_RIGHT 0x1AF -> base 0x15010090 */
#define MT_KEY_LEFT_LO       0x00a2u /* KEY_TACT_LEFT 0x015 -> base 0x150100a0 */
#define MT_VT_SETTING_NODE   0x15712ec8u
#define MT_NODE_SEL_INDEX    0x1547c995u
#define MT_NODE_IDX_CHILD    0x1547c939u
#define MT_NODE_SET_SEL_IDX  0x1547ce59u
#elif defined(TARGET_A7C_203)
/* ILCE-7C FW 2.03 (Sony CE Linux 8.2.7.6, reference_layout_ilce7c_203.txt). */
#define MT_SYS_GET_INST      0x0632f025u
#define MT_GET_POS           0x0632f30du
#define MT_WGT_LOOKUP        0x063085efu
#define MT_WGT_IS_HIT        0x0632b375u
#define MT_WGT_INH_MODE      0x0632bc11u
#define MT_VIEW_MGR_SLOT     0x071a534cu
#define MT_EVMGR_SLOT        0x071a5210u
#define MT_OP_NEW            0x05e20c44u
#define MT_EV_CTOR           0x065b82e9u
#define MT_EVMGR_PUSH        0x065b9895u
#define MT_VT_MENU_TAB       0x16158540u
#define MT_VT_VIEW_SETTING   0x160fb570u
#define MT_MENU_BINDING      0x15de690du
#define MT_MENU_REFRESH      0x15de7689u
#define MT_MENU_MAIN_STATE   0x15de59d5u
#define MT_MENU_ENTER_SEL    0x15de75bdu
#define MT_POPUP_OPEN        0x15dcefc1u
#define MT_POPUP_CANCEL      0x15de6db9u
#define MT_POPUP_UP          0x15de6827u
#define MT_POPUP_DOWN        0x15de6851u
#define MT_POPUP_SET_ROW     0x15dd0371u
#define MT_POPUP_CONFIRM     0x15dcf7ebu
#define MT_POPUP_APPLY       0x158d1c21u
/* FW 2.03 key events (viewUnified2.so key table): press = base + 2. */
#define MT_KEY_ENTER_LO      0x0042u
#define MT_KEY_UP_LO         0x0052u
#define MT_KEY_DOWN_LO       0x0062u
#define MT_KEY_RIGHT_LO      0x0072u
#define MT_KEY_LEFT_LO       0x0082u
#define MT_KEY_MENU_LO       0x00f2u
#define MT_POPUP_BY_KEYS     1
#define MT_NAV_BY_KEYS       1
#define MT_VT_SETTING_NODE   0x172a8fd8u
#define MT_NODE_SEL_INDEX    0x16ec7529u
#define MT_NODE_IDX_CHILD    0x16ec74cdu
#define MT_NODE_SET_SEL_IDX  0x16ec79edu
#elif defined(TARGET_A6100)
/* ILCE-6100 FW 1.00 (reference_layout_a6100.txt). */
#define MT_SYS_GET_INST      0x06308d31u
#define MT_GET_POS           0x06309019u
#define MT_WGT_LOOKUP        0x062e27dfu
#define MT_WGT_IS_HIT        0x06305081u
#define MT_WGT_INH_MODE      0x0631e815u
#define MT_VIEW_MGR_SLOT     0x0713ddacu
#define MT_EVMGR_SLOT        0x0713dc70u
#define MT_OP_NEW            0x05e15974u
#define MT_EV_CTOR           0x06558f7du
#define MT_EVMGR_PUSH        0x0655a529u
#define MT_VT_MENU_TAB       0x15f201d8u
#define MT_VT_VIEW_SETTING   0x15ec9278u
#define MT_MENU_BINDING      0x15b929e9u
#define MT_MENU_REFRESH      0x15b936c9u
#define MT_MENU_MAIN_STATE   0x15b91aedu
#define MT_MENU_ENTER_SEL    0x15b935fdu
#define MT_POPUP_OPEN        0x15b97119u
#define MT_POPUP_CANCEL      0x15b92e05u
#define MT_POPUP_UP          0x15b92905u
#define MT_POPUP_DOWN        0x15b9292fu
#define MT_POPUP_SET_ROW     0x15b984c9u
#define MT_POPUP_CONFIRM     0x15b97943u
#define MT_POPUP_APPLY       0x157f964du
#define MT_VT_SETTING_NODE   0x16ebb400u
#define MT_NODE_SEL_INDEX    0x16bc8013u
#define MT_NODE_IDX_CHILD    0x16bc7fc3u
#define MT_NODE_SET_SEL_IDX  0x16bc84d7u
#else
#define MT_SYS_GET_INST      0x06308d31u
#define MT_GET_POS           0x06309019u
#define MT_WGT_LOOKUP        0x062e27dfu
#define MT_WGT_IS_HIT        0x06305081u
#define MT_WGT_INH_MODE      0x0631e815u
#define MT_VIEW_MGR_SLOT     0x0713D7ECu
#define MT_EVMGR_SLOT        0x07089984u
#define MT_OP_NEW            0x05E15974u
#define MT_EV_CTOR           0x05E14E20u
#define MT_EVMGR_PUSH        0x05E18D5Du
#define MT_VT_MENU_TAB       0x15f1f1d0u
#define MT_VT_VIEW_SETTING   0x15EC8270u
#define MT_MENU_BINDING      0x15b91431u
#define MT_MENU_REFRESH      0x15b92111u
#define MT_MENU_MAIN_STATE   0x15b90535u
#define MT_MENU_ENTER_SEL    0x15b92045u
#define MT_POPUP_OPEN        0x15b95b61u
#define MT_POPUP_CANCEL      0x15b9184du
#define MT_POPUP_UP          0x15b9134du
#define MT_POPUP_DOWN        0x15b91377u
#define MT_POPUP_SET_ROW     0x15b96f11u
#define MT_POPUP_CONFIRM     0x15b9638bu
#define MT_POPUP_APPLY       0x157f8ca5u
#define MT_VT_SETTING_NODE   0x16c183e8u
#define MT_NODE_SEL_INDEX    0x16925c17u
#define MT_NODE_IDX_CHILD    0x16925bc7u
#define MT_NODE_SET_SEL_IDX  0x169260dbu
#endif

#ifndef MT_UNIVERSAL
#ifndef MT_KEY_ENTER_LO
#define MT_KEY_ENTER_LO      0x0052u
#define MT_KEY_MENU_LO       0x0102u
#endif

#ifdef TARGET_ILCE7M3
#define MT_TAB_POPUP         0xf7c8u
#define MT_TAB_ROOT          0x181acu
#define MT_TAB_BOXES         0x0b80u
#define MT_TAB_BAR_FOCUS     0x01bcu
#define MT_TAB_ROW           0x01dcu
#define MT_TAB_POPUP_ROW     0x01e0u
#define MT_TAB_PAGE_DOTS     0x161b4u
#define MT_TAB_ROWS          0x9298u
#define MT_TAB_ROW_STRIDE    0x10a8u
#define MT_POPUP_PNODE       0x6310u
#define MT_POPUP_VIS_CNT     0x6300u
#define MT_POPUP_TOP         0x630cu
#define MT_POPUP_CUR_ROW     0x630du
#define MT_POPUP_ROW1        0x1050u
#define MT_POPUP_ROW1_STRIDE 0x0370u
#define MT_POPUP_ROW2        0x3578u
#define MT_POPUP_PANEL       0x02f8u
#define MT_POPUP_TITLE       0x5f80u
#define MT_POPUP_BOX_EXTRA   0x5ad4u
#define MT_POPUP_SCROLLBAR   0x2670u
#else
#define MT_TAB_POPUP         0xfb20u
#define MT_TAB_ROOT          0x186acu
#define MT_TAB_BOXES         0x0b9cu
#define MT_TAB_BAR_FOCUS     0x01d8u
#define MT_TAB_ROW           0x01f8u
#define MT_TAB_POPUP_ROW     0x01fcu
#define MT_TAB_PAGE_DOTS     0x166b4u
#define MT_TAB_ROWS          0x9350u
#define MT_TAB_ROW_STRIDE    0x1118u
#define MT_POPUP_PNODE       0x6490u
#define MT_POPUP_VIS_CNT     0x6480u
#define MT_POPUP_TOP         0x648cu
#define MT_POPUP_CUR_ROW     0x648du
#define MT_POPUP_ROW1        0x1070u
#define MT_POPUP_ROW1_STRIDE 0x0398u
#define MT_POPUP_ROW2        0x36a8u
#define MT_POPUP_PANEL       0x064cu
#define MT_POPUP_TITLE       0x60d8u
#define MT_POPUP_BOX_EXTRA   0x5c04u
#define MT_POPUP_SCROLLBAR   0x2780u
#endif
#endif /* !MT_UNIVERSAL */

struct mt_point {
    float x;
    float y;
};

struct mt_full_event {
    uint32_t seq;
    uint32_t tid;
    uint32_t action;
    uint32_t target;
    int32_t x;
    int32_t y;
    uint32_t tab;
    uint32_t page;
    uint32_t row;
};

struct mt_full_state {
    uint32_t magic;
    uint32_t version;
    uint32_t enabled;
    uint32_t count;
    uint32_t inflight;
    uint32_t capacity;
    uint32_t last_action;
    uint32_t last_target;
    int32_t last_x;
    int32_t last_y;
    uint32_t last_err;
    int32_t press_x;
    int32_t press_y;
    uint32_t press_valid;
    struct mt_full_event events[MT_EVENT_CAP];
#if defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203) || defined(MT_UNIVERSAL)
    uint32_t tp_obj;
    uint32_t tp_saved;
#endif
#ifdef MT_SMOD_V2
    uint32_t touch_cb; /* cached FilmSimulations live_touch_dispatch address (get_live_touch_cb);
                        * absent in the legacy fixed-address variant, whose state size is exact */
#endif
#ifdef MT_UNIVERSAL
    uint32_t target_idx; /* TGT1 bss_idx_off = 644 */
#endif
};

#ifdef MT_SMOD_V2
extern uint8_t __smod_bss[] __attribute__((visibility("hidden")));
#define MT_STATE ((volatile struct mt_full_state *)__smod_bss)
#if defined(MT_UNIVERSAL)
_Static_assert(sizeof(struct mt_full_state) == 648u, "MTF2 universal state layout");
_Static_assert(__builtin_offsetof(struct mt_full_state, target_idx) == 644u, "MTF2 target_idx offset");
static inline const struct mt_target_desc *mt_tgt(void) {
    uint32_t idx = MT_STATE->target_idx;
    return &mt_targets[idx < MT_TARGET_COUNT ? idx : 0u];
}
#elif defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203)
_Static_assert(sizeof(struct mt_full_state) == 644u, "MTF2 state layout");
#else
_Static_assert(sizeof(struct mt_full_state) == 636u, "MTF2 state layout");
#endif
#else
#define MT_STATE ((volatile struct mt_full_state *)MT_STATE_ADDR)
#endif

extern uint32_t mt_original_release(void *, void *) __attribute__((visibility("hidden")));
extern uint32_t mt_original_press(void *, void *) __attribute__((visibility("hidden")));
#if defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203) || defined(MT_UNIVERSAL)
extern uint32_t mt_original_tp_set(void *, int, int) __attribute__((visibility("hidden")));
#endif

static uint32_t rd32(uint32_t addr, unsigned off) {
    return *(const volatile uint32_t *)(addr + off);
}

static unsigned rd8(uint32_t addr, unsigned off) {
    return *(const volatile uint8_t *)(addr + off);
}

static inline uint32_t primary_widget_system(void) {
#ifdef MT_SMOD_V2
    /* This libObj accessor returns the live singleton, whose heap address is not relocatable. */
    uint32_t (*get_instance)(void) = (void *)MT_SYS_GET_INST;
    return get_instance();
#else
    return MT_SYSTEM_ADDR;
#endif
}

static uint32_t get_tid(void) {
    register uint32_t r0 __asm__("r0") = 0;
    register uint32_t r7 __asm__("r7") = 224;
    __asm__ volatile("svc 0" : "+r"(r0) : "r"(r7) : "memory", "cc");
    return r0;
}

static int iabs(int v) {
    return v < 0 ? -v : v;
}

static void record_event(volatile struct mt_full_state *s, uint32_t action, uint32_t target,
                         int32_t x, int32_t y, uint32_t tab, uint32_t page, uint32_t row) {
    uint32_t idx = __sync_fetch_and_add(&s->count, 1u);
    s->last_action = action;
    s->last_target = target;
    s->last_x = x;
    s->last_y = y;
    if (idx < MT_EVENT_CAP) {
        volatile struct mt_full_event *e = &s->events[idx];
        e->tid = get_tid();
        e->action = action;
        e->target = target;
        e->x = x;
        e->y = y;
        e->tab = tab;
        e->page = page;
        e->row = row;
        __sync_synchronize();
        e->seq = idx + 1u;
    }
}

static void sync_refresh(uint32_t menu) {
    void (*binding)(uint32_t) = (void *)MT_MENU_BINDING;
    void (*refresh)(uint32_t, uint32_t) = (void *)MT_MENU_REFRESH;
    binding(menu);
    refresh(menu, 0u);
}

static uint32_t find_setting_menu_view(uint32_t menu) {
    uint32_t vid = rd32(menu, 0x14cu);
    uint32_t vm = rd32(MT_VIEW_MGR_SLOT, 0u);
    if (!vm) {
        return 0u;
    }
    int cnt = (int)rd32(vm, 0u);
    uint32_t entries = rd32(vm, 0x20u);
    if (!entries || cnt <= 0 || cnt > 128) {
        return 0u;
    }
    for (int i = 0; i < cnt; i++) {
        uint32_t ent = entries + (uint32_t)i * 16u;
        uint32_t vwrap = rd32(ent, 4u);
        if (!vwrap || rd32(ent, 8u) != vid) {
            continue;
        }
        if (rd32(vwrap, 0u) == MT_VT_VIEW_SETTING) {
            return vwrap;
        }
        uint32_t inner = rd32(vwrap, 0x18u);
        if (inner && rd32(inner, 0u) == MT_VT_VIEW_SETTING) {
            return inner;
        }
    }
    return 0u;
}

static inline uint32_t event_id_1501(uint16_t lo) {
    uint32_t hi = 0x1501u;
    __asm__("" : "+r"(hi));
    return (hi << 16) | lo;
}

static void push_async_event(uint32_t event_id, uint8_t ev_type) {
#if defined(MT_UNIVERSAL)
    uint32_t mgr = MT_HAS_FLAG(MT_FLAG_EVMGR_DIRECT) ? rd32(MT_EVMGR_SLOT, 0u) : rd32(rd32(MT_EVMGR_SLOT, 0u), 0u);
#elif defined(TARGET_ILCE6400_8257) || defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203) || defined(TARGET_ILCE7RM4) || defined(TARGET_ILCE7RM4A) || defined(TARGET_A6100)
    uint32_t mgr = rd32(MT_EVMGR_SLOT, 0u);
#else
    uint32_t mgr = rd32(rd32(MT_EVMGR_SLOT, 0u), 0u);
#endif
    if (!mgr || !event_id) {
        return;
    }
    void *(*op_new)(uint32_t) = (void *)MT_OP_NEW;
    void (*ev_ctor)(void *, uint32_t, uint8_t, uint8_t) = (void *)MT_EV_CTOR;
    void (*evmgr_push)(uint32_t, void *, uint32_t) = (void *)MT_EVMGR_PUSH;
    void *ev = op_new(16u);
    if (!ev) {
        return;
    }
    ev_ctor(ev, event_id, ev_type, 1u);
    evmgr_push(mgr, ev, 1u);
}

#ifndef MTD
#define MTD(c, a, b) ((void)0)
#endif
static void handle_popup_touch(volatile struct mt_full_state *s, uint32_t menu,
                               int16_t x, int16_t y, int dx, int dy, int has_press) {
    uint32_t popup = menu + MT_TAB_POPUP;
    uint32_t pnode = rd32(popup, MT_POPUP_PNODE);
    MTD(38, pnode, pnode ? rd32(pnode, 0u) : 0u);
#if defined(MT_UNIVERSAL)
    if (!pnode) {
        return;
    }
    if (MT_HAS_FLAG(MT_FLAG_VT_RANGE)) {
        if ((uint32_t)(rd32(pnode, 0u) - MT_VT_SETTING_NODE + 0x20000u) >= 0xc0000u) {
            return;
        }
    } else if (rd32(pnode, 0u) != MT_VT_SETTING_NODE) {
        return;
    }
#elif defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203)
    uint32_t vt_base = MT_VT_SETTING_NODE;
    __asm__("" : "+r"(vt_base));
    if (!pnode || (uint32_t)(rd32(pnode, 0u) - vt_base + 0x20000u) >= 0xc0000u) {
        return;
    }
#else
    if (!pnode || rd32(pnode, 0u) != MT_VT_SETTING_NODE) {
        return;
    }
#endif

    int (*is_hit)(uint32_t, const struct mt_point *) = (void *)MT_WGT_IS_HIT;
    void (*cancel_popup)(uint32_t) = (void *)MT_POPUP_CANCEL;
    void (*popup_up)(uint32_t) = (void *)MT_POPUP_UP;
    void (*popup_down)(uint32_t) = (void *)MT_POPUP_DOWN;
    void (*set_popup_row)(uint32_t, uint32_t) = (void *)MT_POPUP_SET_ROW;
    void (*confirm_popup)(uint32_t) = (void *)MT_POPUP_CONFIRM;
    void (*apply_popup)(uint32_t) = (void *)MT_POPUP_APPLY;
    uint32_t view = find_setting_menu_view(menu);

    unsigned total = rd32(pnode, 8u);
    unsigned vis_cnt = rd8(popup, MT_POPUP_VIS_CNT);
    MTD(39, (total << 8) | vis_cnt, (rd8(popup, MT_POPUP_TOP) << 8) | rd8(popup, MT_POPUP_CUR_ROW));
    if (total < 1u || total > 128u || vis_cnt < 1u || vis_cnt > MT_MAX_ROWS) {
        return;
    }

    if (has_press && iabs(dy) >= 36 && iabs(dy) > iabs(dx)) {
        uint32_t dir = dy < 0 ? 1u : 0u;
#if defined(MT_UNIVERSAL)
        if (MT_HAS_FLAG(MT_FLAG_POPUP_BY_KEYS)) {
            push_async_event(event_id_1501(dir ? MT_KEY_DOWN_LO : MT_KEY_UP_LO), 4u);
        } else if (dir) {
            popup_down(menu);
        } else {
            popup_up(menu);
        }
#elif defined(MT_POPUP_BY_KEYS)
        (void)popup_up; (void)popup_down;
        push_async_event(event_id_1501(dir ? MT_KEY_DOWN_LO : MT_KEY_UP_LO), 4u);
#else
        if (dir) {
            popup_down(menu);
        } else {
            popup_up(menu);
        }
#endif
        record_event(s, MT_ACT_POPUP_SCROLL, dir, x, y, 0u, 0u, rd8(popup, MT_POPUP_CUR_ROW));
        return;
    }

    unsigned top = rd8(popup, MT_POPUP_TOP);
    struct mt_point pt = {(float)x, (float)y};

    for (unsigned r = 0; r < vis_cnt; r++) {
        unsigned opt = top + r + 1u;
        if (opt > total) {
            break;
        }
        if (is_hit(popup + MT_POPUP_ROW1 + r * MT_POPUP_ROW1_STRIDE, &pt) ||
            is_hit(popup + MT_POPUP_ROW2 + r * 0x220u, &pt)) {
#if defined(MT_UNIVERSAL)
            if (MT_HAS_FLAG(MT_FLAG_POPUP_BY_KEYS)) {
                unsigned cur = rd8(popup, MT_POPUP_CUR_ROW);
                MTD(40, (top << 16) | (cur << 8) | r, (total << 8) | vis_cnt);
                if (cur < vis_cnt) {
                    unsigned n;
                    if (r > cur) {
                        for (n = cur; n < r; n++) push_async_event(event_id_1501(MT_KEY_DOWN_LO), 4u);
                    } else {
                        for (n = r; n < cur; n++) push_async_event(event_id_1501(MT_KEY_UP_LO), 4u);
                    }
                    push_async_event(event_id_1501(MT_KEY_ENTER_LO), 4u);
                }
            } else {
                set_popup_row(popup, r);
                *(volatile uint32_t *)(menu + MT_TAB_POPUP_ROW) = top + r;
                if (view) {
                    apply_popup(view);
                } else {
                    confirm_popup(popup);
                }
            }
#elif defined(MT_POPUP_BY_KEYS)
            (void)set_popup_row; (void)apply_popup; (void)confirm_popup;
            {
                unsigned cur = rd8(popup, MT_POPUP_CUR_ROW);
                MTD(40, (top << 16) | (cur << 8) | r, (total << 8) | vis_cnt);
                if (cur < vis_cnt) {
                    unsigned n;
                    if (r > cur) {
                        for (n = cur; n < r; n++) push_async_event(event_id_1501(MT_KEY_DOWN_LO), 4u);
                    } else {
                        for (n = r; n < cur; n++) push_async_event(event_id_1501(MT_KEY_UP_LO), 4u);
                    }
                    push_async_event(event_id_1501(MT_KEY_ENTER_LO), 4u);
                }
            }
#else
            set_popup_row(popup, r);
            *(volatile uint32_t *)(menu + MT_TAB_POPUP_ROW) = top + r;
            if (view) {
                apply_popup(view);
            } else {
                confirm_popup(popup);
            }
#endif
            record_event(s, MT_ACT_POPUP_SELECT, opt, x, y, view, top, r + 1u);
            return;
        }
    }

#if defined(MT_UNIVERSAL)
    int outside_popup;
    if (MT_HAS_FLAG(MT_FLAG_POPUP_BY_KEYS)) {
        outside_popup = !is_hit(popup + MT_POPUP_SCROLLBAR, &pt);
    } else {
        outside_popup = (!is_hit(popup + MT_POPUP_PANEL, &pt) || x < 80 || x > 560 || y < 32 || y > 456) &&
                        !is_hit(popup + MT_POPUP_TITLE, &pt) && !is_hit(popup + MT_POPUP_BOX_EXTRA, &pt) &&
                        !is_hit(popup + MT_POPUP_SCROLLBAR, &pt);
    }
    if (outside_popup) {
        if (MT_HAS_FLAG(MT_FLAG_POPUP_BY_KEYS) || view) {
            push_async_event(event_id_1501(MT_KEY_MENU_LO), 4u);
        } else {
            cancel_popup(menu);
        }
        record_event(s, MT_ACT_POPUP_CANCEL, 0u, x, y, view, 0u, rd8(popup, MT_POPUP_CUR_ROW));
    }
#else
#if defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203)
    MTD(42, (is_hit(popup + MT_POPUP_PANEL, &pt) << 2) | (is_hit(popup + MT_POPUP_TITLE, &pt) << 1) |
            is_hit(popup + MT_POPUP_BOX_EXTRA, &pt), (x << 16) | (uint16_t)y);
    if (!is_hit(popup + MT_POPUP_SCROLLBAR, &pt)) {
#else
    if ((!is_hit(popup + MT_POPUP_PANEL, &pt) || x < 80 || x > 560 || y < 32 || y > 456) &&
        !is_hit(popup + MT_POPUP_TITLE, &pt) && !is_hit(popup + MT_POPUP_BOX_EXTRA, &pt) &&
        !is_hit(popup + MT_POPUP_SCROLLBAR, &pt)) {
#endif
#ifdef MT_POPUP_BY_KEYS
        (void)cancel_popup;
        MTD(41, x, y);
        push_async_event(event_id_1501(MT_KEY_MENU_LO), 4u);
#else
        if (view) {
            push_async_event(event_id_1501(MT_KEY_MENU_LO), 4u);
        } else {
            cancel_popup(menu);
        }
#endif
        record_event(s, MT_ACT_POPUP_CANCEL, 0u, x, y, view, 0u, rd8(popup, MT_POPUP_CUR_ROW));
    }
#endif
}

#if defined(MT_NAV_BY_KEYS) || defined(MT_UNIVERSAL)
static void push_keys(unsigned lo, unsigned n) {
    if (n > 40u) {
        n = 40u;
    }
    while (n--) {
        push_async_event(event_id_1501(lo), 4u);
    }
}

#endif

static void handle_menu_touch(volatile struct mt_full_state *s, uint32_t system, uint32_t mouse) {
    int16_t x = 0, y = 0;
    void (*get_pos)(uint32_t, unsigned, int16_t *, int16_t *) = (void *)MT_GET_POS;
    get_pos(system, mouse, &x, &y);

    int has_press = (s->press_valid != 0u);
    int dx = (int)x - s->press_x;
    int dy = (int)y - s->press_y;
    s->press_valid = 0u;

    if (x == 32767 || y == 32767) {
        return;
    }

    uint32_t err = ~0u;
    uint32_t (*lookup)(uint32_t, uint32_t, uint32_t, uint32_t *) = (void *)MT_WGT_LOOKUP;
    uint32_t menu = lookup(0xaadca2c7u, 0xdfdc8dddu, 0xa056f604u, &err);
    if (err || !menu || rd32(menu, 0u) != MT_VT_MENU_TAB || rd32(menu, 0x1cu) != menu) {
        return;
    }

    int (*main_state)(uint32_t) = (void *)MT_MENU_MAIN_STATE;
    int (*inherited_mode)(uint32_t) = (void *)MT_WGT_INH_MODE;
    int (*popup_open)(uint32_t) = (void *)MT_POPUP_OPEN;
    if (rd8(menu, 0x21u) != 2u || inherited_mode(menu) > 2) {
        return;
    }

    if (popup_open(menu + MT_TAB_POPUP)) {
        if (s->enabled >= 2u) {
            handle_popup_touch(s, menu, x, y, dx, dy, has_press);
        }
        return;
    }

    if (!main_state(menu)) {
        return;
    }

    if (s->enabled < 2u) {
        record_event(s, MT_ACT_NONE, 0u, x, y, menu, 0u, 0u);
        return;
    }

    uint32_t root = rd32(menu, MT_TAB_ROOT);
    if (!root || rd32(root, 0u) != MT_VT_SETTING_NODE) {
        return;
    }

    int (*selected_index)(uint32_t, unsigned *) = (void *)MT_NODE_SEL_INDEX;
    int (*indexed_child)(uint32_t, unsigned, uint32_t *) = (void *)MT_NODE_IDX_CHILD;
    int (*set_selected_index)(uint32_t, unsigned) = (void *)MT_NODE_SET_SEL_IDX;
    int (*is_hit)(uint32_t, const struct mt_point *) = (void *)MT_WGT_IS_HIT;
    int (*enter_selected)(uint32_t, uint32_t) = (void *)MT_MENU_ENTER_SEL;

    unsigned tabs = rd32(root, 8u), tab_sel = 0;
    if (tabs < 1u || tabs > MT_MAX_TABS ||
        selected_index(root, &tab_sel) != 1 || tab_sel < 1u || tab_sel > tabs) {
        return;
    }

    struct mt_point pt = {(float)x, (float)y};
    int is_swipe = has_press && iabs(dx) >= 48 && iabs(dx) > 2 * iabs(dy);

    /* Tab taps need only the real root: they work with tab-bar focus (menu+MT_TAB_BAR_FOCUS) and in tabs whose
     * content is not a plain setting tree (My Menu, Mods). Rows/pages/swipe keep the full checks below. */
    if (!is_swipe) {
        struct mt_point tab_pt = pt;
        if (y >= 0 && y <= 64) {
            tab_pt.y = 32.0f; /* generous vertical band for top tab bar */
        }
        for (unsigned i = 0; i < tabs; i++) {
            uint32_t box = menu + MT_TAB_BOXES + i * 0x220u;
            if (is_hit(box, &pt) || (y >= 0 && y <= 64 && is_hit(box, &tab_pt))) {
                unsigned target = i + 1u;
#if defined(MT_UNIVERSAL)
                if (MT_HAS_FLAG(MT_FLAG_NAV_BY_KEYS)) {
                    if (target != tab_sel) {
                        if (!rd8(menu, MT_TAB_BAR_FOCUS)) {
                            uint32_t cur_row = rd32(menu, MT_TAB_ROW);
                            push_keys(MT_KEY_UP_LO, (cur_row < MT_MAX_ROWS ? cur_row : 0u) + 1u);
                        }
                        push_keys(target > tab_sel ? MT_KEY_RIGHT_LO : MT_KEY_LEFT_LO,
                                  target > tab_sel ? target - tab_sel : tab_sel - target);
                        push_keys(MT_KEY_DOWN_LO, 1u);
                    } else if (rd8(menu, MT_TAB_BAR_FOCUS)) {
                        push_keys(MT_KEY_DOWN_LO, 1u);
                    }
                } else if (target != tab_sel) {
                    if (set_selected_index(root, target) == 1) {
                        sync_refresh(menu);
                    } else {
                        s->last_err = 1u;
                    }
                }
                record_event(s, MT_ACT_TAB, target, x, y, tab_sel, 0u, 0u);
                return;
#elif defined(MT_NAV_BY_KEYS)
                if (target != tab_sel) {
                    if (!rd8(menu, MT_TAB_BAR_FOCUS)) {
                        uint32_t cur_row = rd32(menu, MT_TAB_ROW);
                        push_keys(MT_KEY_UP_LO, (cur_row < MT_MAX_ROWS ? cur_row : 0u) + 1u);
                    }
                    push_keys(target > tab_sel ? MT_KEY_RIGHT_LO : MT_KEY_LEFT_LO,
                              target > tab_sel ? target - tab_sel : tab_sel - target);
                    push_keys(MT_KEY_DOWN_LO, 1u);
                } else if (rd8(menu, MT_TAB_BAR_FOCUS)) {
                    push_keys(MT_KEY_DOWN_LO, 1u);
                }
                record_event(s, MT_ACT_TAB, target, x, y, tab_sel, 0u, 0u);
                return;
#else
                if (target != tab_sel) {
                    if (set_selected_index(root, target) == 1) {
                        sync_refresh(menu);
                    } else {
                        s->last_err = 1u;
                    }
                }
                record_event(s, MT_ACT_TAB, target, x, y, tab_sel, 0u, 0u);
                return;
#endif
            }
        }
    }

    if (rd8(menu, MT_TAB_BAR_FOCUS)) {
        return; /* tab-bar focus: only tab taps are handled */
    }

    uint32_t tab_node = 0;
    if (indexed_child(root, tab_sel, &tab_node) != 1 || !tab_node ||
        rd32(tab_node, 0u) != MT_VT_SETTING_NODE) {
#if defined(MT_NAV_BY_KEYS) || defined(MT_UNIVERSAL)
#if defined(MT_UNIVERSAL)
        if (MT_HAS_FLAG(MT_FLAG_NAV_BY_KEYS)) {
#endif
        uint32_t cur_row = rd32(menu, MT_TAB_ROW);
        if (is_swipe) {
            push_keys(dx < 0 ? MT_KEY_RIGHT_LO : MT_KEY_LEFT_LO, 1u);
            record_event(s, MT_ACT_SWIPE_PAGE, dx < 0 ? 1u : 2u, x, y, tab_sel, 0u, cur_row + 1u);
            return;
        }
        if (cur_row < MT_MAX_ROWS) {
            for (unsigned r = 0; r < MT_MAX_ROWS; r++) {
                if (is_hit(menu + MT_TAB_ROWS + r * MT_TAB_ROW_STRIDE, &pt)) {
                    if (r != cur_row) {
                        push_keys(r > cur_row ? MT_KEY_DOWN_LO : MT_KEY_UP_LO,
                                  r > cur_row ? r - cur_row : cur_row - r);
                        record_event(s, MT_ACT_ROW_SELECT, r + 1u, x, y, tab_sel, 0u, cur_row + 1u);
                    } else {
                        push_async_event(event_id_1501(MT_KEY_ENTER_LO), 4u);
                        record_event(s, MT_ACT_ROW_ENTER, r + 1u, x, y, tab_sel, 0u, cur_row + 1u);
                    }
                    return;
                }
            }
        }
#if defined(MT_UNIVERSAL)
        }
#endif
#endif
        return;
    }

    unsigned pages = rd32(tab_node, 8u), page_sel = 0;
    uint32_t page_node = 0;
    if (pages < 1u || pages > MT_MAX_PAGES ||
        selected_index(tab_node, &page_sel) != 1 || page_sel < 1u || page_sel > pages ||
        indexed_child(tab_node, page_sel, &page_node) != 1 || !page_node ||
        rd32(page_node, 0u) != MT_VT_SETTING_NODE) {
        return;
    }

    unsigned rows = rd32(page_node, 8u), row_sel = 0;
    if (rows < 1u || rows > MT_MAX_ROWS ||
        selected_index(page_node, &row_sel) != 1 || row_sel < 1u || row_sel > rows ||
        rd32(menu, MT_TAB_ROW) != row_sel - 1u) {
        return;
    }

    /* Horizontal swipe: left = next page/tab, right = prev page/tab */
    if (is_swipe) {
#if defined(MT_UNIVERSAL)
        if (MT_HAS_FLAG(MT_FLAG_NAV_BY_KEYS)) {
            push_keys(dx < 0 ? MT_KEY_RIGHT_LO : MT_KEY_LEFT_LO, 1u);
            record_event(s, MT_ACT_SWIPE_PAGE, dx < 0 ? 1u : 2u, x, y, tab_sel, page_sel, row_sel);
            { MTD(14, x, y); return; }
        }
#elif defined(MT_NAV_BY_KEYS)
        push_keys(dx < 0 ? MT_KEY_RIGHT_LO : MT_KEY_LEFT_LO, 1u);
        record_event(s, MT_ACT_SWIPE_PAGE, dx < 0 ? 1u : 2u, x, y, tab_sel, page_sel, row_sel);
        { MTD(14, x, y); return; }
#endif
        if (dx < 0) {
            if (page_sel < pages) {
                set_selected_index(tab_node, page_sel + 1u);
            } else {
                set_selected_index(root, tab_sel < tabs ? tab_sel + 1u : 1u);
            }
        } else {
            if (page_sel > 1u) {
                set_selected_index(tab_node, page_sel - 1u);
            } else {
                set_selected_index(root, tab_sel > 1u ? tab_sel - 1u : tabs);
            }
        }
        sync_refresh(menu);
        record_event(s, MT_ACT_SWIPE_PAGE, dx < 0 ? 1u : 2u, x, y, tab_sel, page_sel, row_sel);
        return;
    }

    for (unsigned p = 0; p < pages; p++) {
        if (is_hit(menu + MT_TAB_PAGE_DOTS + p * 0x220u, &pt)) {
#if defined(MT_UNIVERSAL)
            if (MT_HAS_FLAG(MT_FLAG_NAV_BY_KEYS)) {
                if (p + 1u != page_sel) {
                    push_keys(p + 1u > page_sel ? MT_KEY_RIGHT_LO : MT_KEY_LEFT_LO,
                              p + 1u > page_sel ? p + 1u - page_sel : page_sel - p - 1u);
                }
            } else if (p + 1u != page_sel) {
#elif defined(MT_NAV_BY_KEYS)
            if (p + 1u != page_sel) {
                push_keys(p + 1u > page_sel ? MT_KEY_RIGHT_LO : MT_KEY_LEFT_LO,
                          p + 1u > page_sel ? p + 1u - page_sel : page_sel - p - 1u);
            }
            if (0) {
#else
            if (p + 1u != page_sel) {
#endif
                if (set_selected_index(tab_node, p + 1u) == 1) {
                    sync_refresh(menu);
                } else {
                    s->last_err = 2u;
                }
            }
            record_event(s, MT_ACT_PAGE, p + 1u, x, y, tab_sel, page_sel, row_sel);
            return;
        }
    }

    for (unsigned r = 0; r < rows; r++) {
        if (is_hit(menu + MT_TAB_ROWS + r * MT_TAB_ROW_STRIDE, &pt)) {
            if (r + 1u != row_sel) {
#if defined(MT_UNIVERSAL)
                if (MT_HAS_FLAG(MT_FLAG_NAV_BY_KEYS)) {
                    push_keys(r + 1u > row_sel ? MT_KEY_DOWN_LO : MT_KEY_UP_LO,
                              r + 1u > row_sel ? r + 1u - row_sel : row_sel - r - 1u);
                } else if (set_selected_index(page_node, r + 1u) == 1) {
                    sync_refresh(menu);
                } else {
                    s->last_err = 3u;
                }
#elif defined(MT_NAV_BY_KEYS)
                push_keys(r + 1u > row_sel ? MT_KEY_DOWN_LO : MT_KEY_UP_LO,
                          r + 1u > row_sel ? r + 1u - row_sel : row_sel - r - 1u);
#else
                if (set_selected_index(page_node, r + 1u) == 1) {
                    sync_refresh(menu);
                } else {
                    s->last_err = 3u;
                }
#endif
                record_event(s, MT_ACT_ROW_SELECT, r + 1u, x, y, tab_sel, page_sel, row_sel);
            } else {
                uint32_t view = find_setting_menu_view(menu);
                if (view) {
                    push_async_event(event_id_1501(MT_KEY_ENTER_LO), 4u);
                } else {
                    uint32_t leaf = 0;
                    if (indexed_child(page_node, r + 1u, &leaf) == 1 && leaf) {
                        enter_selected(menu, leaf);
                    } else {
                        s->last_err = 4u;
                    }
                }
                record_event(s, MT_ACT_ROW_ENTER, r + 1u, x, y, view, page_sel, row_sel);
            }
            return;
        }
    }
}

typedef uint32_t (*live_touch_cb_t)(uint32_t kind, int32_t px, int32_t py, int32_t rx, int32_t ry);

static long mtf_sc3(long n, long a, long b, long c) {
    register long r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c;
    register long r7 __asm__("r7") = n;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static int is_menu_active(void) {
    uint32_t err = ~0u;
    uint32_t (*lookup)(uint32_t, uint32_t, uint32_t, uint32_t *) = (void *)MT_WGT_LOOKUP;
    uint32_t menu = lookup(0xaadca2c7u, 0xdfdc8dddu, 0xa056f604u, &err);
    if (err || !menu || rd32(menu, 0u) != MT_VT_MENU_TAB || rd32(menu, 0x1cu) != menu) {
        return 0;
    }
    int (*inherited_mode)(uint32_t) = (void *)MT_WGT_INH_MODE;
    if (rd8(menu, 0x21u) != 2u || inherited_mode(menu) > 2) {
        return 0;
    }
    return 1;
}

static live_touch_cb_t read_live_touch_cb(void) {
    int fd = (int)mtf_sc3(5, (long)"/tmp_bt/mods/.live_touch_cb", 0, 0);
    if (fd < 0) return (live_touch_cb_t)0;
    uint32_t rec[3] = {0u, 0u, 0u};
    long n = mtf_sc3(3, fd, (long)rec, 12);
    mtf_sc3(6, fd, 0, 0);
    if (n != 12 || rec[0] != 0x4C565443u || (rec[1] & 1u) == 0u || rec[1] < 0x00100000u) {
        return (live_touch_cb_t)0;
    }
    uint32_t h = 2166136261u;
    const uint8_t *b = (const uint8_t *)rec;
    for (uint32_t i = 0; i < 8u; i++) {
        h ^= b[i];
        h *= 16777619u;
    }
    if (h != rec[2]) return (live_touch_cb_t)0;
    return (live_touch_cb_t)(uintptr_t)rec[1];
}

/* Cached callback resolution (thread-contention audit): read_live_touch_cb does an open/read/close
 * of /tmp_bt/mods/.live_touch_cb on the Sony input thread for every touch press and release.
 * Resolve once per ON and reuse: MLv2 never unmaps a loaded mod, and FilmSimulations' dispatch
 * checks its own magic and returns 0 while it is OFF, so a cached pointer stays valid (and
 * behaviour-identical) across its OFF/ON toggles — the same pointer value is re-published on
 * re-ON. The cache is cleared in mt_life and re-resolved on the next touch if FilmSimulations
 * loads after us. The legacy fixed-address variant (no MT_SMOD_V2) keeps the per-touch read:
 * its state lives in camera memory at an exact size, with no room for the cache field. */
static live_touch_cb_t get_live_touch_cb(volatile struct mt_full_state *s) {
#ifdef MT_SMOD_V2
    if (s->touch_cb) return (live_touch_cb_t)(uintptr_t)s->touch_cb;
    live_touch_cb_t cb = read_live_touch_cb();
    if (cb) s->touch_cb = (uint32_t)(uintptr_t)cb;
    return cb;
#else
    (void)s;
    return read_live_touch_cb();
#endif
}

uint32_t mt_full_press(void *system, void *message) {
    volatile struct mt_full_state *s = MT_STATE;
    if (s->magic != MT_FULL_MAGIC || s->version != MT_FULL_VERSION) {
        return mt_original_press(system, message);
    }
    __sync_fetch_and_add(&s->inflight, 1u);
    if (s->enabled && system && message && (uint32_t)system == primary_widget_system()) {
        unsigned mouse = ((const uint8_t *)message)[0x14];
        if (mouse < 4u && !is_menu_active()) {
            live_touch_cb_t cb = get_live_touch_cb(s);
            if (cb) {
                int16_t px = 0, py = 0;
                void (*get_pos)(uint32_t, unsigned, int16_t *, int16_t *) = (void *)MT_GET_POS;
                get_pos((uint32_t)system, mouse, &px, &py);
                if (px != 32767 && py != 32767 && cb(0u, px, py, px, py) != 0u) {
                    s->press_x = px;
                    s->press_y = py;
                    s->press_valid = 2u;
                    __sync_fetch_and_sub(&s->inflight, 1u);
                    return 0u;
                }
            }
        }
    }
    uint32_t result = mt_original_press(system, message);
    if (s->enabled && system && message && (uint32_t)system == primary_widget_system()) {
        unsigned mouse = ((const uint8_t *)message)[0x14];
        if (mouse < 4u) {
            int16_t px = 0, py = 0;
            void (*get_pos)(uint32_t, unsigned, int16_t *, int16_t *) = (void *)MT_GET_POS;
            get_pos((uint32_t)system, mouse, &px, &py);
            if (px != 32767 && py != 32767) {
                s->press_x = px;
                s->press_y = py;
                s->press_valid = 1u;
            }
        }
    }
    __sync_fetch_and_sub(&s->inflight, 1u);
    return result;
}

uint32_t mt_full_release(void *system, void *message) {
    volatile struct mt_full_state *s = MT_STATE;
    if (s->magic != MT_FULL_MAGIC || s->version != MT_FULL_VERSION) {
        return mt_original_release(system, message);
    }
    __sync_fetch_and_add(&s->inflight, 1u);
    if (s->enabled && system && message && (uint32_t)system == primary_widget_system() && s->press_valid == 2u) {
        unsigned mouse = ((const uint8_t *)message)[0x14];
        int32_t px = s->press_x;
        int32_t py = s->press_y;
        s->press_valid = 0u;
        if (mouse < 4u && !is_menu_active()) {
            live_touch_cb_t cb = get_live_touch_cb(s);
            if (cb) {
                int16_t rx = 0, ry = 0;
                void (*get_pos)(uint32_t, unsigned, int16_t *, int16_t *) = (void *)MT_GET_POS;
                get_pos((uint32_t)system, mouse, &rx, &ry);
                if (rx != 32767 && ry != 32767) {
                    cb(1u, px, py, rx, ry);
                }
            }
        }
        __sync_fetch_and_sub(&s->inflight, 1u);
        return 0u;
    }
    uint32_t result = mt_original_release(system, message);
    if (s->enabled && system && message && (uint32_t)system == primary_widget_system()) {
        unsigned mouse = ((const uint8_t *)message)[0x14];
        if (mouse < 4u) {
            handle_menu_touch(s, (uint32_t)system, mouse);
        } else {
            s->last_err = 99u;
        }
    }
    __sync_fetch_and_sub(&s->inflight, 1u);
    return result;
}

#ifdef MT_SMOD_V2
/* Mod Loader v2 lifecycle: on(1) runs after both hooks are applied, off(0) before they are
 * reverted. Until the magic is published (and after it is cleared) both hooks only forward to
 * the original functions. The mapping is never freed, so a thread still inside a hook after
 * OFF keeps executing valid code. */
#if defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203) || defined(MT_UNIVERSAL)
uint32_t mt_tp_set_hook(void *tp, int enable, int mask) {
    volatile struct mt_full_state *s = MT_STATE;
    s->tp_obj = (uint32_t)tp;
    s->tp_saved = ((uint32_t)(enable & 0xff)) | (((uint32_t)(mask & 0xff)) << 8);
    if (s->magic == MT_FULL_MAGIC && s->version == MT_FULL_VERSION && s->enabled) {
        enable = 1;
        if (mask == 0) mask = 1;
    }
    return mt_original_tp_set(tp, enable, mask);
}
#endif

void mt_life(int on) {
    volatile struct mt_full_state *s = MT_STATE;
    if (on) {
        s->magic = 0u;
        __sync_synchronize();
        s->version = MT_FULL_VERSION;
        s->capacity = MT_EVENT_CAP;
        s->press_valid = 0u;
        s->touch_cb = 0u; /* re-resolve lazily on the next touch */
        s->enabled = 2u;
        __sync_synchronize();
        s->magic = MT_FULL_MAGIC;
#if defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203)
        if (s->tp_obj != 0u) {
            mt_original_tp_set((void *)s->tp_obj, 1, 1);
        }
#endif
    } else {
        s->enabled = 0u;
        s->touch_cb = 0u;
        __sync_synchronize();
        s->magic = 0u;
#if defined(TARGET_ILCE7M3) || defined(TARGET_A7C_203)
        if (s->tp_obj != 0u) {
            mt_original_tp_set((void *)s->tp_obj, (int)(s->tp_saved & 0xffu), (int)((s->tp_saved >> 8) & 0xffu));
        }
#endif
    }
    __sync_synchronize();
}
#endif
