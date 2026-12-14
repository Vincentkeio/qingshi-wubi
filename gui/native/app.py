# -*- coding: utf-8 -*-
"""原生设置中心主窗口：顶部品牌栏 + 左侧分类导航 + 页面容器 + 底部按钮。"""
import ctypes
import ctypes.wintypes as wt
import threading
import time

from . import ui, w32
from .ui import Panel, Label, Button

user32 = w32.user32
gdi32 = w32.gdi32

NAV_W = 206
FOOTER_H = 70
MIN_W = 900
MIN_H = 620

NAV_ITEMS = ["常用设置", "外观", "词库", "自定义词条", "自定义词序",
             "快捷键", "备份与更新", "关于"]

PM_REMOVE = 0x0001
user32.PeekMessageW.argtypes = [ctypes.POINTER(w32.MSG), wt.HWND, wt.UINT, wt.UINT, wt.UINT]
user32.TranslateMessage.argtypes = [ctypes.POINTER(w32.MSG)]
user32.DispatchMessageW.argtypes = [ctypes.POINTER(w32.MSG)]
user32.DispatchMessageW.restype = ctypes.c_ssize_t
user32.GetMessageW.argtypes = [ctypes.POINTER(w32.MSG), wt.HWND, wt.UINT, wt.UINT]
user32.PostQuitMessage.argtypes = [ctypes.c_int]
user32.SetForegroundWindow.argtypes = [wt.HWND]
user32.FindWindowW.restype = wt.HWND
user32.FindWindowW.argtypes = [wt.LPCWSTR, wt.LPCWSTR]
user32.GetWindowRect.argtypes = [wt.HWND, ctypes.POINTER(w32.RECT)]
user32.SetTimer.argtypes = [wt.HWND, ctypes.c_size_t, wt.UINT, ctypes.c_void_p]
user32.KillTimer.argtypes = [wt.HWND, ctypes.c_size_t]


class NavItem(Button):
    """Use the Windows symbol font alongside native button labels."""
    ICONS = ("\ue713", "\ue790", "\ue82d", "\ue70f", "\ue8cb", "\ue765", "\ue895", "\ue946")

    def __init__(self, nav, index, name):
        self.index = index
        super().__init__(nav, name, on_click=lambda: nav.on_select(index))

    def draw_item(self, di):
        g = w32.Gdi(di.hDC)
        w, h = di.rcItem.right, di.rcItem.bottom
        active = self.index == self.parent.selected
        bg = ui.PRIMARY if active else (ui.BTN_HOVER if self.hover else self.parent.bg)
        fg = ui.BG_PANEL if active else ui.TEXT
        s = ui.s
        w32.fill(g, (0, 0, w, h), self.parent.bg)
        w32.round_fill(g, (0, 0, w, h), s(7), ui.PRIMARY_HOVER if self.pressed else bg)
        if self.pressed:
            fg = ui.BG_PANEL
        w32.text(g, self.ICONS[self.index], (s(14), 0, s(40), h),
                 ui.FONTS.get(16, face="Segoe MDL2 Assets"), fg)
        w32.text(g, self.text_value, (s(44), 0, w - s(6), h),
                 ui.FONTS.get(13, w32.FW_SEMIBOLD if active else w32.FW_NORMAL), fg)
        if di.itemState & ui.ODS_FOCUS:
            w32.round_stroke(g, (s(3), s(3), w - s(3), h - s(3)), s(5), fg)
        g.free()


class Nav(Panel):
    def __init__(self, parent):
        super().__init__(parent, bg=ui.SIDEBAR)
        self.selected = 0
        self.on_select = parent.switch
        self.items = [NavItem(self, i, title) for i, title in enumerate(NAV_ITEMS)]
        self.wizard = Button(self, "打开设置向导", on_click=parent.open_wizard)

    def layout(self, height):
        step = min(47, max(31, (height - 200) // 8))
        for i, item in enumerate(self.items):
            item.move(14, 100 + i * step + (12 if i >= 6 else 0), NAV_W - 28, step - 5)
        self.wizard.move(18, height - 52, NAV_W - 36, 34)
        self.invalidate()

    def paint(self, g, width, height):
        s = ui.s
        ui.brand_mark(g, 24, 26, 38)
        w32.text(g, "青石五笔", (s(73), s(23), width, s(46)),
                 ui.FONTS.get(17, w32.FW_SEMIBOLD), ui.TEXT_STRONG)
        w32.text(g, "设置中心  v" + ui.APP_VERSION, (s(74), s(47), width, s(66)),
                 ui.FONTS.get(11), ui.MUTED)
        w32.line(g, width - 1, 0, width - 1, height, ui.BORDER)
        for y in (s(82), self.items[6].base[1] - s(9), height - s(70)):
            w32.line(g, s(20), y, width - s(20), y, ui.BORDER)


class Footer(Panel):
    def __init__(self, parent, rect, on_ok, on_apply, on_cancel):
        super().__init__(parent, rect, bg=ui.BG_APP)
        self.status = Label(self, "", (28, 0, 420, FOOTER_H), px=12, color=ui.MUTED)
        self.btn_cancel = Button(self, "取消", (0, 0, 58, 36), kind="ghost", on_click=on_cancel)
        self.btn_apply = Button(self, "应用", (0, 0, 80, 36), kind="normal", on_click=on_apply)
        self.btn_ok = Button(self, "确定", (0, 0, 80, 36), kind="primary", on_click=on_ok)

    def paint(self, g, width, height):
        w32.line(g, 0, 0, width, 0, ui.BORDER)

    def layout(self, width):
        self.btn_ok.move(width - 112, 17, 84, 36)
        self.btn_apply.move(width - 204, 17, 84, 36)
        self.btn_cancel.move(width - 296, 17, 84, 36)
        self.status.move(28, 24, max(120, width - 336), 24)

    def set_status(self, text, kind="muted"):
        self.status.set_text(text)
        self.status.color = {"muted": ui.MUTED, "ok": 0x2C6B3F, "err": 0xA52626}.get(kind, ui.MUTED)
        self.status.invalidate()


class BusyWindow(Panel):
    """耗时操作时的等待窗口（自绘 + 动画进度条）。"""

    cls = "QSBusy"
    popup = True

    def __init__(self, parent, title, message, hint):
        ui.register_class("QSBusy")
        self.children = []
        self.bg = ui.BG_PANEL
        self.scroll = False
        self.offset = 0
        self.content_h = 0
        self.combo_item_h = 26
        self._brush = None
        self.title_text = title
        self.message = message
        self.hint = hint
        self.phase = 0
        self.parent_window = parent
        ui.Widget.__init__(self, parent, title, (0, 0, 420, 150),
                           style=w32.WS_POPUP | w32.WS_BORDER | w32.WS_CLIPCHILDREN)
        user32.SetTimer(self.hwnd, 1, 33, None)

    def show_centered(self):
        owner = self.parent_window.hwnd if self.parent_window else None
        rect = w32.RECT()
        w, h = ui.s(420), ui.s(150)
        if owner:
            user32.GetWindowRect(owner, ctypes.byref(rect))
            x = rect.left + (rect.right - rect.left - w) // 2
            y = rect.top + (rect.bottom - rect.top - h) // 2
            user32.SetWindowPos(self.hwnd, None, x, y, w, h, w32.SWP_NOZORDER)
        user32.ShowWindow(self.hwnd, w32.SW_SHOW)
        self.invalidate()
        if owner:
            user32.EnableWindow(owner, False)

    def close(self):
        user32.KillTimer(self.hwnd, 1)
        if self.parent_window:
            user32.EnableWindow(self.parent_window.hwnd, True)
        user32.DestroyWindow(self.hwnd)

    def on_message(self, msg, wparam, lparam):
        if msg == w32.WM_TIMER:
            self.phase = (self.phase + 1) % 40
            self.invalidate()
            return 0
        if msg == w32.WM_CLOSE:
            return 0
        return super().on_message(msg, wparam, lparam)

    def paint(self, g, width, height):
        ui.w32.text(g, self.message, (ui.s(24), ui.s(22), width - ui.s(24), ui.s(50)),
                    ui.FONTS.get(15, w32.FW_SEMIBOLD), ui.TEXT_STRONG)
        ui.w32.text(g, self.hint, (ui.s(24), ui.s(52), width - ui.s(24), ui.s(96)),
                    ui.FONTS.get(12), ui.MUTED, w32.DT_LEFT | w32.DT_WORDBREAK | w32.DT_NOPREFIX)
        bar = (ui.s(24), ui.s(112), width - ui.s(24), ui.s(118))
        ui.w32.round_fill(g, bar, ui.s(3), 0xE5E5E5)
        span = bar[2] - bar[0]
        seg = span // 4
        pos = (self.phase % 40) / 40.0 * (span + seg) - seg
        left = int(max(bar[0], bar[0] + pos))
        right = int(min(bar[2], bar[0] + pos + seg))
        if right > left:
            ui.w32.round_fill(g, (left, bar[1], right, bar[3]), ui.s(3), 0x202020)


def pump():
    msg = w32.MSG()
    while user32.PeekMessageW(ctypes.byref(msg), None, 0, 0, PM_REMOVE):
        user32.TranslateMessage(ctypes.byref(msg))
        user32.DispatchMessageW(ctypes.byref(msg))


def run_with_busy(parent, title, message, hint, func):
    window = BusyWindow(parent, title, message, hint)
    window.show_centered()
    box = {}

    def worker():
        try:
            box["value"] = func()
        except Exception as error:      # noqa: BLE001
            box["error"] = error

    thread = threading.Thread(target=worker, daemon=True)
    thread.start()
    while thread.is_alive():
        pump()
        time.sleep(0.01)
    pump()
    window.close()
    if "error" in box:
        raise box["error"]
    return box.get("value")


class App:
    """主窗口。"""

    cls = "QSApp"

    def __init__(self, cfg):
        from .pages import PAGES
        from rime_config import APP_VER
        ui.register_class("QSApp")
        ui.APP_VERSION = APP_VER
        self.cfg = cfg
        self.children = []
        self.pages = []
        style = w32.WS_OVERLAPPEDWINDOW | w32.WS_CLIPCHILDREN
        window_w, window_h = ui.client_window_size(1060, 720, style)
        self.hwnd = user32.CreateWindowExW(
            0, self.cls, "青石五笔输入法 · 设置",
            style,
            w32.CW_USEDEFAULT, w32.CW_USEDEFAULT, window_w, window_h,
            None, None, w32.kernel32.GetModuleHandleW(None), None)
        ui.BY_HWND[self.hwnd] = self
        self.nav = Nav(self)
        self.footer = Footer(self, (0, 0, 0, FOOTER_H), self.ok, self.apply, self.close)
        for factory in PAGES:
            page = factory(self)
            page.show(False)
            self.pages.append(page)
        self.current = -1
        self.revision = None
        self.retry = False
        self.relayout()
        self.switch(0)
        self.load()
        ui.center_on_monitor(self.hwnd, window_w, window_h, fit=True)

    # ---- 窗口消息 ----
    def on_message(self, msg, wparam, lparam):
        ready = bool(getattr(self, "pages", None))
        if msg == w32.WM_SIZE:
            if ready:
                self.relayout()
            return 0
        if msg == w32.WM_ERASEBKGND:
            return 1
        if msg == w32.WM_PAINT:
            if not ready:
                return user32.DefWindowProcW(self.hwnd, msg, wparam, lparam)
            ps = w32.PAINTSTRUCT()
            hdc = user32.BeginPaint(self.hwnd, ctypes.byref(ps))
            g = w32.Gdi(hdc)
            rc = w32.RECT()
            user32.GetClientRect(self.hwnd, ctypes.byref(rc))
            ui.w32.fill(g, (0, 0, rc.right, rc.bottom), ui.BG_APP)
            g.free()
            user32.EndPaint(self.hwnd, ctypes.byref(ps))
            return 0
        if msg in (w32.WM_CTLCOLORSTATIC, w32.WM_CTLCOLORBTN):
            hdc = w32.HDC(wparam)
            gdi32.SetBkMode(hdc, w32.TRANSPARENT)
            gdi32.SetTextColor(hdc, w32.rgb(ui.TEXT))
            return 1
        if msg == w32.WM_DRAWITEM:
            di = ctypes.cast(lparam, ctypes.POINTER(ui.DRAWITEMSTRUCT)).contents
            target = ui.BY_HWND.get(di.hwndItem)
            if target is not None and hasattr(target, "draw_item"):
                target.draw_item(di)
                return 1
            return 0
        if msg == w32.WM_COMMAND:
            target = ui.BY_HWND.get(lparam)
            if target is not None:
                target.on_command(w32.hiword(wparam))
                return 0
        if msg == w32.WM_GETMINMAXINFO:
            info = ctypes.cast(lparam, ctypes.POINTER(MINMAXINFO)).contents
            info.ptMinTrackSize.x = ui.s(MIN_W)
            info.ptMinTrackSize.y = ui.s(MIN_H)
            return 0
        if msg == w32.WM_CLOSE:
            if self.has_changes() and not ui.confirm(
                    self, "仍有未应用的修改。放弃修改并关闭设置中心吗？", "关闭设置"):
                return 0
            user32.DestroyWindow(self.hwnd)
            return 0
        if msg == w32.WM_DESTROY:
            user32.PostQuitMessage(0)
            return 0
        return user32.DefWindowProcW(self.hwnd, msg, wparam, lparam)

    # ---- 布局 ----
    def relayout(self):
        rc = w32.RECT()
        user32.GetClientRect(self.hwnd, ctypes.byref(rc))
        w, h = int(rc.right / ui.SCALE), int(rc.bottom / ui.SCALE)
        if not w or not h:
            return
        self.nav.move(0, 0, NAV_W, h)
        self.nav.layout(h)
        self.footer.move(NAV_W, h - FOOTER_H, w - NAV_W, FOOTER_H)
        self.footer.layout(w - NAV_W)
        if self.current >= 0:
            self.layout_page(self.pages[self.current], w, h)

    def layout_page(self, page, w, h):
        page.move(NAV_W, 0, w - NAV_W, h - FOOTER_H)
        page.layout(w - NAV_W)
        page.set_content(page.content_height)
        page.set_offset(page.offset)
        page.invalidate()

    def switch(self, index):
        if index == self.current:
            return
        if self.current >= 0:
            self.pages[self.current].show(False)
        self.current = index
        self.nav.selected = index
        for item in self.nav.items:
            item.invalidate()
        page = self.pages[index]
        page.set_offset(0)
        rc = w32.RECT()
        user32.GetClientRect(self.hwnd, ctypes.byref(rc))
        self.layout_page(page, int(rc.right / ui.SCALE), int(rc.bottom / ui.SCALE))
        page.show(True)
        page.on_show()

    def open_wizard(self):
        from .wizard import open_wizard
        if self.has_changes() and not ui.confirm(
                self, "完成向导后会放弃尚未应用的修改。继续打开向导吗？", "设置向导"):
            return
        open_wizard(self, self.cfg)

    def navigate(self, msg):
        focused = ui.BY_HWND.get(user32.GetFocus())
        if getattr(focused, "recording", False):
            return False
        if isinstance(focused, NavItem) and msg.wParam in (0x26, 0x28):
            index = (focused.index + (1 if msg.wParam == 0x28 else -1)) % len(self.pages)
            self.switch(index)
            user32.SetFocus(self.nav.items[index].hwnd)
            return True
        if msg.wParam == 9 and user32.GetKeyState(0x11) & 0x8000:
            delta = -1 if user32.GetKeyState(0x10) & 0x8000 else 1
            self.switch((self.current + delta) % len(self.pages))
            user32.SetFocus(self.nav.items[self.current].hwnd)
            return True
        if msg.wParam not in (9, 13):
            return False
        page = self.pages[self.current]
        controls = [self.nav.items[self.current], *ui.tab_stops(page),
                    *ui.tab_stops(self.footer), self.nav.wizard]
        return ui.navigate(msg, controls)

    def close(self):
        user32.PostMessageW(self.hwnd, w32.WM_CLOSE, 0, 0)

    # ---- 配置读写 ----
    def load(self):
        for page in self.pages:
            page.load()
        self.phrase_snapshot = self.pages[3].phrases.copy()
        self.revision = self.settings_state()
        self.retry = False
        self.deploy_pending = False
        self.restart_pending = False
        self.dirty = False
        self.footer.set_status(self.summary())

    def summary(self):
        common, appearance = self.pages[:2]
        schema = common.cards.get(common.schema)
        theme = self.cfg.SKINS[appearance.theme]["name"]
        return f"{schema.name if schema else common.schema}   ·   {theme}"

    def settings_state(self):
        common, appearance, _, phrases, _, hot = self.pages[:6]
        return (common.collect(), appearance.collect(), phrases.phrases != self.phrase_snapshot, hot.values())

    def has_changes(self):
        return self.revision is not None and self.settings_state() != self.revision

    def refresh_status(self):
        changed = self.has_changes()
        if changed != self.dirty:
            self.dirty = changed
            self.footer.set_status("有未应用的修改" if changed else
                                   ("应用未完成，请重试" if self.retry else self.summary()))

    def ok(self):
        if (not self.retry and not self.has_changes()) or self.apply():
            self.close()

    def apply(self):
        """点「应用」：写配置 → 按需部署 / 重启服务。"""
        import hotkeys
        from fixed_order import ensure_fixed_order

        self.footer.set_status("正在保存…")
        try:
            values = self.collect()
        except ValueError as error:
            ui.message(self, str(error), "无法保存", "warn")
            self.footer.set_status("保存失败：请检查填写内容", "err")
            return False
        cfg = self.cfg
        hot = values["hotkeys"]
        try:
            shortcut_values = hotkeys.validate(hot.values())
        except ValueError as error:
            self.switch(5)
            hot.show_error(str(error))
            self.footer.set_status("快捷键有冲突，请检查后重试", "err")
            ui.message(self, str(error), "快捷键未保存", "warn")
            return False
        shift_commit = values["shift_commit"] and "Shift" in shortcut_values["ascii_mode"]
        shortcuts_changed = (shortcut_values != hot.snapshot or
                             shift_commit != hot.shift_snapshot)
        try:
            phrases_changed = values["phrases"] != self.phrase_snapshot
            if phrases_changed and cfg.read_phrases() != self.phrase_snapshot:
                raise ValueError("词条已在其他窗口更新。为避免覆盖，请重新打开设置中心后再编辑。")
            cfg.write_default(values["schema"], values["page_size"])
            cfg.write_schema_switches(values["schema"], {
                "traditional": values["traditional"],
                "full_shape": values["full_shape"],
                "ascii_punct": values["ascii_punct"],
                "shift_commit": values["shift_commit"],
                "shift_toggle": "Shift" in shortcut_values["ascii_mode"],
            })
            if not (cfg.set_shift_letter_direct(values["shift_direct"]) and
                    cfg.set_no_candidate_beep(values["beep"]) and
                    cfg.set_auto_commit_unique(values["auto_commit"])):
                raise OSError("无法写入当前用户的输入设置，请检查注册表权限。")
            cfg.set_symbols_direct(values["symbols_direct"])
            cfg.set_digit_separator(values["digit_separator"])
            cfg.write_weasel(values["style"])
            ensure_fixed_order(cfg.dir)
            if shortcuts_changed or cfg.exists(hotkeys.FILE):
                hotkeys.apply(cfg.dir, shortcut_values, values["shift_commit"])
            if phrases_changed:
                cfg.write_phrases(values["phrases"])
                self.phrase_snapshot = values["phrases"].copy()
                self.restart_pending = True
        except Exception as error:      # noqa: BLE001
            ui.message(self, str(error), "保存失败", "error")
            self.footer.set_status("保存失败", "err")
            return False

        self.retry = True
        self.revision = self.settings_state()
        self.dirty = False
        self.restart_pending |= shortcuts_changed

        def activate():
            # Deployment checks parse several large YAML files. Keep them off the UI thread.
            engine_changed = (shortcuts_changed or hotkeys.needs_deploy(cfg.dir) or
                              cfg.symbols_need_deploy(values["symbols_direct"]) or
                              cfg.digit_separator_need_deploy(values["digit_separator"]))
            self.restart_pending |= engine_changed
            if self.deploy_pending or engine_changed or cfg.appearance_needs_deploy():
                self.deploy_pending = True
                if not cfg.deploy(wait=True):
                    return False
                self.deploy_pending = False
            return cfg.restart_server() if self.restart_pending else cfg.reload(wait=True)

        try:
            ok = run_with_busy(self, "正在应用设置", "正在更新输入法配置…",
                               "正在检查配置并应用修改，请稍候。",
                               activate)
        except Exception as error:
            ui.message(self, str(error), "设置已保存，应用失败", "warn")
            ok = False
        if not ok:
            self.footer.set_status("已保存，应用未完成。请点击「应用」重试。", "err")
            return False
        self.load()
        self.footer.set_status("已保存并应用", "ok")
        return True

    def collect(self):
        data = {}
        for page in self.pages:
            data.update(page.collect())
        return data


class MINMAXINFO(ctypes.Structure):
    _fields_ = [("ptReserved", wt.POINT), ("ptMaxSize", wt.POINT), ("ptMaxPosition", wt.POINT),
                ("ptMinTrackSize", wt.POINT), ("ptMaxTrackSize", wt.POINT)]
