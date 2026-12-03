-- Shared LuaLVGL installer UI for Canopus production watchfaces.
-- Matches Corona's home status card + HyperOS system action rows + a
-- KernelSU-style secondary scrollable log view.
local M = {}

local STATUS_THEMES = {
    idle = { bg = 0x676767, sub = 0xe2e2e2, asset = "status_idle.bin" },
    ok = { bg = 0x1da362, sub = 0xc6e8d8, asset = "status_ok.bin" },
    warn = { bg = 0xdf9725, sub = 0xf7e5c8, asset = "status_warn.bin" },
    err = { bg = 0xda593c, sub = 0xf6d5ce, asset = "status_err.bin" },
}

local LOG_STYLES = {
    info = { color = 0x7ec4ff, prefix = "> " },
    ok = { color = 0x5ce08d, prefix = "+ " },
    warn = { color = 0xffbd44, prefix = "! " },
    err = { color = 0xff6b6b, prefix = "x " },
    dim = { color = 0x9aa4b2, prefix = "- " },
    raw = { color = 0xd8dee9, prefix = "" },
}

local CLEAR_CONFIRM_MS = 4000

function M.create(lvgl, opts)
    opts = opts or {}
    local script_path = opts.script_path or SCRIPT_PATH or ""
    local width = lvgl.HOR_RES()
    local height = lvgl.VER_RES()
    local xwide = width >= 400
    local wide = width >= 300

    local layout = xwide and {
        header_h = 72, header_x = 45, header_mid = true, header_font = 32, clock_medium = false,
        card_w = 416, card_h = 120, card_gap_top = 0, card_gap_bottom = 8,
        row_w = 416, row_h = 84, row_gap = 8, row_radius = 32, row_font = 34,
        icon_w = 138, icon_h = 145, icon_x = 278, icon_y = -12,
        text_col_w = 258, text_x = 20, title_font = 36, title_y = 18, sub_font = 28, sub_y = 64,
        scroll_y = 72, scroll_h = 340, scroll_pad_x = 20, scroll_radius = 32, log_font = 22,
        back_w = 368, back_h = 72, back_y = 422, back_font = 30,
    } or (wide and {
        header_h = 56, header_x = 18, header_y = 10, header_font = 32,
        card_w = 324, card_h = 100, card_gap_top = 12, card_gap_bottom = 12,
        row_w = 324, row_h = 72, row_gap = 12, row_radius = 24, row_font = 28,
        icon_w = 138, icon_h = 145, icon_x = 186, icon_y = -7,
        text_col_w = 183, text_x = 14, title_font = 32, title_y = 12, sub_font = 22, sub_y = 54,
        scroll_y = 64, scroll_h = 336, scroll_pad_x = 12, scroll_radius = 20, log_font = 18,
        back_w = 324, back_h = 60, back_y = 408, back_font = 24,
    } or {
        header_h = 68, header_x = 0, header_y = 3, header_font = 24,
        card_w = 204, card_h = 100, card_gap_top = 18, card_gap_bottom = 14,
        row_w = 204, row_h = 74, row_gap = 12, row_radius = 24, row_font = 24,
        icon_w = 92, icon_h = 97, icon_x = 133, icon_y = 1,
        text_col_w = 134, text_x = 14, title_font = 30, title_y = 14, sub_font = 17, sub_y = 54,
        scroll_y = 74, scroll_h = 348, scroll_pad_x = 10, scroll_radius = 20, log_font = 14,
        back_w = 172, back_h = 58, back_y = 432, back_font = 20,
    })

    local card_w = layout.card_w
    local card_h = layout.card_h
    local row_w = layout.row_w
    local row_h = layout.row_h
    local row_gap = layout.row_gap
    local card_x = math.floor((width - card_w) / 2)
    local row_x = math.floor((width - row_w) / 2)
    local header_h = layout.header_h
    local card_y = header_h + layout.card_gap_top
    local install_y = card_y + card_h + layout.card_gap_bottom
    local clear_y = install_y + row_h + row_gap
    local log_y = clear_y + row_h + row_gap

    local FLAG = lvgl.FLAG or {}
    local ALIGN = lvgl.ALIGN or {}
    local EVENT = lvgl.EVENT or {}

    local function make_font(size, medium)
        local name = medium and "MiSans-Medium" or "MiSans-Regular"
        local ok, f = pcall(lvgl.Font, name, size)
        if ok and f then return f end
        return lvgl.Font("MiSans-Regular", size)
    end

    local function pos(x, y)
        return { type = ALIGN.TOP_LEFT or 1, x_ofs = x, y_ofs = y }
    end

    -- Watchface containers must clear SCROLLABLE and add CLICKABLE + EVENT_BUBBLE
    -- so long-press gestures bubble up to the firmware watchface selector.
    local function enable_watchface_bubble(obj, clickable)
        if FLAG.SCROLLABLE then obj:clear_flag(FLAG.SCROLLABLE) end
        if clickable and FLAG.CLICKABLE then obj:add_flag(FLAG.CLICKABLE) end
        if FLAG.EVENT_BUBBLE then obj:add_flag(FLAG.EVENT_BUBBLE) end
    end

    local function bind_click(obj, fn)
        if EVENT.CLICKED and obj.onevent then
            obj:onevent(EVENT.CLICKED, function() fn() end)
        elseif obj.onClicked then
            obj:onClicked(function() fn() end)
        end
    end

    local clock_widgets = {}
    local clock_hour, clock_min = nil, nil
    if type(os) == "table" and type(os.date) == "function" then
        local ok_d, now = pcall(os.date, "*t")
        if ok_d and type(now) == "table" then
            clock_hour = tonumber(now.hour)
            clock_min = tonumber(now.min)
        end
    end

    local function format_clock()
        if clock_hour and clock_min then
            return string.format("%02d:%02d", clock_hour % 24, clock_min % 60)
        end
        return ""
    end

    local function refresh_clocks()
        local text = format_clock()
        for i = 1, #clock_widgets do
            clock_widgets[i]:set { text = text }
        end
    end

    -- Build a HyperOS-aligned page header:
    -- XWide (REDMI Watch 6): 432x72 lvx_page_title with left title (x=45, Medium 32)
    -- and right timeview (x=-45, Regular 32), vertically centered.
    -- Wide (Band 10 Pro): left title (x=18, y=10, 32px) + right time (x=-18, y=10, 32px).
    -- Narrow (Band 11): top curved time along the pill arc + centered title (y=36, 26px).
    local function create_header(parent, title_text, bubble)
        local title_label, clock_obj
        if wide then
            if layout.header_mid then
                local header_box = lvgl.Object(parent, {
                    w = width, h = layout.header_h,
                    bg_color = 0x000000, bg_opa = lvgl.OPA(100),
                    border_width = 0, pad_all = 0, radius = 0,
                    align = pos(0, 0),
                })
                if bubble then
                    enable_watchface_bubble(header_box, true)
                elseif FLAG.SCROLLABLE then
                    header_box:clear_flag(FLAG.SCROLLABLE)
                end
                title_label = lvgl.Label(header_box, {
                    text_font = make_font(layout.header_font, true),
                    text = title_text,
                    text_color = 0xffffff,
                    align = { type = ALIGN.LEFT_MID or 7, x_ofs = layout.header_x, y_ofs = 0 },
                })
                clock_obj = lvgl.Label(header_box, {
                    text_font = make_font(layout.header_font, layout.clock_medium ~= false),
                    text = format_clock(),
                    text_color = 0xffffff,
                    align = { type = ALIGN.RIGHT_MID or 8, x_ofs = -layout.header_x, y_ofs = 0 },
                })
            else
                title_label = lvgl.Label(parent, {
                    text_font = make_font(layout.header_font, true),
                    text = title_text,
                    text_color = 0xffffff,
                    align = pos(layout.header_x, layout.header_y),
                })
                clock_obj = lvgl.Label(parent, {
                    text_font = make_font(layout.header_font, true),
                    text = format_clock(),
                    text_color = 0xffffff,
                    align = { type = ALIGN.TOP_RIGHT or 3, x_ofs = -layout.header_x, y_ofs = layout.header_y },
                })
            end
            clock_widgets[#clock_widgets + 1] = clock_obj
        else
            local text_align_center = (lvgl.TEXT_ALIGN and lvgl.TEXT_ALIGN.CENTER) or 2
            if type(lvgl.CurvedLabel) == "function" then
                clock_obj = lvgl.CurvedLabel(parent, {
                    radius = 84,
                    angle_start = 180,
                    angle_range = 180,
                    text_align = text_align_center,
                    text_font = make_font(24, true),
                    text_color = 0xffffff,
                    text = format_clock(),
                    align = { type = ALIGN.TOP_MID or 2, x_ofs = 0, y_ofs = 3 },
                })
            else
                clock_obj = lvgl.Label(parent, {
                    text_font = make_font(24, true),
                    text = format_clock(),
                    text_color = 0xffffff,
                    align = { type = ALIGN.TOP_MID or 2, x_ofs = 0, y_ofs = 3 },
                })
            end
            clock_widgets[#clock_widgets + 1] = clock_obj
            title_label = lvgl.Label(parent, {
                text_font = make_font(26, true),
                text = title_text,
                text_color = 0xffffff,
                align = { type = ALIGN.TOP_MID or 2, x_ofs = 0, y_ofs = 36 },
            })
        end
        if bubble then
            enable_watchface_bubble(title_label, false)
            enable_watchface_bubble(clock_obj, false)
        else
            if FLAG.SCROLLABLE then title_label:clear_flag(FLAG.SCROLLABLE) end
            if FLAG.SCROLLABLE then clock_obj:clear_flag(FLAG.SCROLLABLE) end
        end
        if FLAG.CLICKABLE then clock_obj:clear_flag(FLAG.CLICKABLE) end
        return title_label
    end

    local rootbase = lvgl.Object(nil, {
        w = width, h = height,
        bg_color = 0x000000, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = 0,
    })
    enable_watchface_bubble(rootbase, true)

    local home_page = lvgl.Object(rootbase, {
        w = width, h = height,
        bg_color = 0x000000, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = 0,
        align = pos(0, 0),
    })
    enable_watchface_bubble(home_page, true)

    create_header(home_page, opts.title or "Canopus", true)

    -- Pure status display card matching Corona's home card (radius 32, clip_corner).
    local status_card = lvgl.Object(home_page, {
        w = card_w, h = card_h,
        bg_color = STATUS_THEMES.idle.bg, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = 32,
        clip_corner = true,
        align = pos(card_x, card_y),
    })
    enable_watchface_bubble(status_card, true)

    local status_icon = nil
    if type(lvgl.Image) == "function" then
        status_icon = lvgl.Image(status_card, {
            w = layout.icon_w,
            h = layout.icon_h,
            align = pos(layout.icon_x, layout.icon_y),
        })
        if FLAG.SCROLLABLE then status_icon:clear_flag(FLAG.SCROLLABLE) end
        if FLAG.EVENT_BUBBLE then status_icon:add_flag(FLAG.EVENT_BUBBLE) end
        if FLAG.HIDDEN then status_icon:add_flag(FLAG.HIDDEN) end
    end

    local text_col_w = layout.text_col_w
    local status_title = lvgl.Label(status_card, {
        text_font = make_font(layout.title_font, true),
        text = "检查中",
        text_color = 0xffffff,
        w = text_col_w,
        align = pos(layout.text_x, layout.title_y),
    })
    enable_watchface_bubble(status_title, false)

    local status_sub = lvgl.Label(status_card, {
        text_font = make_font(layout.sub_font, true),
        text = "",
        text_color = STATUS_THEMES.idle.sub,
        w = text_col_w,
        align = pos(layout.text_x, layout.sub_y),
    })
    enable_watchface_bubble(status_sub, false)

    -- Single-line centered HyperOS action rows (#222222).
    local function create_action_row(y, title_text, title_color)
        local row = lvgl.Object(home_page, {
            w = row_w, h = row_h,
            bg_color = 0x222222, bg_opa = lvgl.OPA(100),
            border_width = 0, pad_all = 0, radius = layout.row_radius,
            align = pos(row_x, y),
        })
        enable_watchface_bubble(row, true)
        local title_label = lvgl.Label(row, {
            text_font = make_font(layout.row_font, true),
            text = title_text,
            text_color = title_color,
            align = ALIGN.CENTER or 0,
        })
        enable_watchface_bubble(title_label, false)
        return {
            obj = row,
            title = title_label,
            default_color = title_color,
            enabled = true,
        }
    end

    local install_row = create_action_row(install_y, "安装 Canopus", 0xffffff)
    local clear_row = create_action_row(clear_y, "清理环境", 0xff5c5c)
    local log_row = create_action_row(log_y, "查看日志", 0xffffff)
    log_row.enabled = false
    log_row.title:set { text_color = 0x666666 }

    -- Clear confirmation state lives strictly on clear_row (never alters status_card)
    -- and auto-disarms after CLEAR_CONFIRM_MS to prevent stale destructive arming.
    local clear_armed = false
    local clear_timer = nil

    local function cancel_clear_timer()
        if clear_timer then
            local old = clear_timer
            clear_timer = nil
            pcall(old.delete, old)
        end
    end

    local function disarm_clear()
        cancel_clear_timer()
        clear_armed = false
        clear_row.obj:set { bg_color = 0x222222 }
        clear_row.title:set {
            text = "清理环境",
            text_color = clear_row.enabled and clear_row.default_color or 0x666666,
        }
    end

    local function arm_clear()
        cancel_clear_timer()
        clear_armed = true
        clear_row.obj:set { bg_color = 0x3b2316 }
        clear_row.title:set { text = "再次点击确认", text_color = 0xffbd44 }
        if type(lvgl.Timer) == "function" then
            local ok, created = pcall(lvgl.Timer, {
                period = CLEAR_CONFIRM_MS,
                repeat_count = 1,
                cb = function()
                    clear_timer = nil
                    if clear_armed then disarm_clear() end
                end,
            })
            if ok and created then clear_timer = created end
        end
    end

    bind_click(install_row.obj, function()
        if clear_armed then
            disarm_clear()
            return
        end
        if install_row.enabled and opts.on_install then opts.on_install() end
    end)

    bind_click(clear_row.obj, function()
        if not clear_row.enabled then return end
        if not clear_armed then
            arm_clear()
            return
        end
        disarm_clear()
        if opts.on_clear then opts.on_clear() end
    end)

    bind_click(status_card, function()
        if clear_armed then disarm_clear() end
    end)

    -- Secondary scrollable log page (KernelSU-style live console).
    local log_page = lvgl.Object(rootbase, {
        w = width, h = height,
        bg_color = 0x000000, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = 0,
        align = pos(0, 0),
    })
    if FLAG.SCROLLABLE then log_page:clear_flag(FLAG.SCROLLABLE) end
    if FLAG.HIDDEN then log_page:add_flag(FLAG.HIDDEN) end

    local log_title = create_header(log_page, "安装日志", false)

    local scroll_y = layout.scroll_y
    local scroll_h = layout.scroll_h
    local scroll_pad_x = layout.scroll_pad_x
    local log_scroll = lvgl.Object(log_page, {
        w = row_w, h = scroll_h,
        bg_color = 0x121212, bg_opa = lvgl.OPA(100),
        border_width = 0, radius = layout.scroll_radius, clip_corner = true,
        pad_top = 10, pad_bottom = 14,
        pad_left = scroll_pad_x, pad_right = scroll_pad_x,
        pad_row = 4,
        align = pos(row_x, scroll_y),
        flex = {
            flex_direction = "column",
            flex_wrap = "nowrap",
            justify_content = "flex-start",
            align_items = "flex-start",
        },
    })
    if FLAG.SCROLLABLE then log_scroll:add_flag(FLAG.SCROLLABLE) end
    for _, name in ipairs({ "SCROLL_CHAIN", "SCROLL_CHAIN_VER", "SCROLL_CHAIN_HOR",
                            "EVENT_BUBBLE", "GESTURE_BUBBLE" }) do
        if FLAG[name] then log_scroll:clear_flag(FLAG[name]) end
    end

    local back_w = layout.back_w
    local back_h = layout.back_h
    local back_y = layout.back_y
    local log_back_btn = lvgl.Object(log_page, {
        w = back_w, h = back_h,
        bg_color = 0x222222, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = math.floor(back_h / 2),
        align = pos(math.floor((width - back_w) / 2), back_y),
    })
    if FLAG.SCROLLABLE then log_back_btn:clear_flag(FLAG.SCROLLABLE) end
    if FLAG.CLICKABLE then log_back_btn:add_flag(FLAG.CLICKABLE) end
    local log_back_label = lvgl.Label(log_back_btn, {
        text_font = make_font(layout.back_font, true),
        text = "返回",
        text_color = 0xffffff,
        align = ALIGN.CENTER or 0,
    })
    if FLAG.SCROLLABLE then log_back_label:clear_flag(FLAG.SCROLLABLE) end

    local log_lines = {}
    local log_busy = false
    local log_has_entries = false
    local log_font = make_font(layout.log_font, false)
    local log_inner_w = row_w - scroll_pad_x * 2

    local function show_home()
        if FLAG.HIDDEN then
            log_page:add_flag(FLAG.HIDDEN)
            home_page:clear_flag(FLAG.HIDDEN)
        end
    end

    local function show_log(title_text)
        if title_text then log_title:set { text = tostring(title_text) } end
        if FLAG.HIDDEN then
            home_page:add_flag(FLAG.HIDDEN)
            log_page:clear_flag(FLAG.HIDDEN)
        end
    end

    bind_click(log_back_btn, function()
        if log_busy then return end
        show_home()
    end)

    bind_click(log_row.obj, function()
        if clear_armed then
            disarm_clear()
            return
        end
        if log_row.enabled and log_has_entries then show_log() end
    end)

    local function sync_log_row()
        local active = log_row.enabled and log_has_entries
        log_row.title:set { text_color = active and log_row.default_color or 0x666666 }
    end

    local delete_callbacks = { cancel_clear_timer }
    if EVENT.DELETE and rootbase.onevent then
        rootbase:onevent(EVENT.DELETE, function()
            for i = 1, #delete_callbacks do
                pcall(delete_callbacks[i])
            end
        end)
    end

    local api = {
        rootbase = rootbase,
        wide = wide,
    }

    function api.set_status(kind, title_text, sub_text)
        local theme = STATUS_THEMES[kind] or STATUS_THEMES.idle
        status_card:set { bg_color = theme.bg }
        status_title:set { text = tostring(title_text or "") }
        status_sub:set { text = tostring(sub_text or ""), text_color = theme.sub }
        if status_icon then
            if theme.asset then
                status_icon:set_src(script_path .. theme.asset)
                if FLAG.HIDDEN then status_icon:clear_flag(FLAG.HIDDEN) end
            else
                if FLAG.HIDDEN then status_icon:add_flag(FLAG.HIDDEN) end
            end
        end
    end

    function api.set_install_row(title_text, enabled)
        if title_text then install_row.title:set { text = tostring(title_text) } end
        if enabled ~= nil then
            install_row.enabled = enabled and true or false
            install_row.title:set {
                text_color = install_row.enabled and install_row.default_color or 0x666666,
            }
        end
    end

    function api.set_clear_enabled(enabled)
        clear_row.enabled = enabled and true or false
        if not clear_row.enabled and clear_armed then
            disarm_clear()
        elseif not clear_armed then
            clear_row.obj:set { bg_color = 0x222222 }
            clear_row.title:set {
                text = "清理环境",
                text_color = clear_row.enabled and clear_row.default_color or 0x666666,
            }
        end
    end

    function api.set_log_enabled(enabled)
        log_row.enabled = enabled and true or false
        sync_log_row()
    end

    function api.open_log(title_text, reset)
        if clear_armed then disarm_clear() end
        if reset then
            for i = 1, #log_lines do
                if log_lines[i].delete then pcall(log_lines[i].delete, log_lines[i]) end
            end
            log_lines = {}
            log_has_entries = false
            sync_log_row()
        end
        show_log(title_text)
    end

    function api.set_log_title(title_text)
        log_title:set { text = tostring(title_text or "") }
    end

    function api.set_log_busy(busy)
        log_busy = busy and true or false
        if log_busy then
            log_back_btn:set { bg_color = 0x1a1a1a }
            log_back_label:set { text = "执行中，请勿熄屏", text_color = 0x777777 }
            if FLAG.CLICKABLE then log_back_btn:clear_flag(FLAG.CLICKABLE) end
        else
            log_back_btn:set { bg_color = 0x222222 }
            log_back_label:set { text = "返回首页", text_color = 0xffffff }
            if FLAG.CLICKABLE then log_back_btn:add_flag(FLAG.CLICKABLE) end
        end
    end

    function api.append_log(text, level)
        local style = LOG_STYLES[level or "raw"] or LOG_STYLES.raw
        local line = lvgl.Label(log_scroll, {
            w = log_inner_w,
            text_font = log_font,
            text = style.prefix .. tostring(text or ""),
            text_color = style.color,
        })
        if FLAG.SCROLLABLE then line:clear_flag(FLAG.SCROLLABLE) end
        log_lines[#log_lines + 1] = line
        log_has_entries = true
        sync_log_row()
        if line.scroll_to_view then pcall(line.scroll_to_view, line, false) end
    end

    function api.has_logs()
        return log_has_entries
    end

    function api.on_delete(fn)
        if type(fn) == "function" then
            delete_callbacks[#delete_callbacks + 1] = fn
        end
    end

    -- Subscribe to firmware dataman clock feeds so the top status bar stays in sync.
    -- Firmware dataman_update_cb delivers float feeds as Q24.8 fixed-point integers
    -- ((int_part << 8) | round(frac * 256)) and 0x7fffffff when invalid.
    local function decode_dataman_clock(val, max_val)
        local n = tonumber(val)
        if not n or n < 0 or n == 0x7fffffff then return nil end
        local decoded = math.floor(n / 256)
        if decoded > max_val then return nil end
        return decoded
    end

    local ok_dm, dataman = pcall(require, "dataman")
    if ok_dm and type(dataman) == "table" and type(dataman.subscribe) == "function" then
        pcall(dataman.subscribe, "timeHour", rootbase, function(_, val)
            local h = decode_dataman_clock(val, 23)
            if h then
                clock_hour = h
                refresh_clocks()
            end
        end)
        pcall(dataman.subscribe, "timeMinute", rootbase, function(_, val)
            local m = decode_dataman_clock(val, 59)
            if m then
                clock_min = m
                refresh_clocks()
            end
        end)
    end

    return api
end

return M
