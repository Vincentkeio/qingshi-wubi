"""Exercise the real Win32 controls with isolated data and no service or registry writes."""
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "gui"))
from native import app, pages, ui, w32, wizard
from rime_config import RimeConfig


class NativeSettingsTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        w32.init_common_controls()

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        cfg = self.cfg = RimeConfig(tmp.name)
        for name in ("set_no_candidate_beep", "set_auto_commit_unique",
                     "set_shift_letter_direct", "deploy", "restart_server", "reload"):
            setattr(cfg, name, Mock(return_value=True))
        for name in ("symbols_need_deploy", "digit_separator_need_deploy", "appearance_needs_deploy"):
            setattr(cfg, name, Mock(return_value=False))
        cfg.write_phrases([("青石", "gg"), ("五笔", "gt")])
        self.start = cfg.read_phrases()
        self.message = self.enterContext(patch.object(ui, "message"))
        self.enterContext(patch.object(app, "run_with_busy", side_effect=lambda *args: args[-1]()))
        self.win = app.App(cfg)
        self.addCleanup(app.pump)
        self.addCleanup(w32.user32.DestroyWindow, self.win.hwnd)
        self.common, self.appearance, self.dictionary, self.phrases = self.win.pages[:4]

    def test_existing_phrases_do_not_restart_on_theme_change(self):
        self.appearance.pick_theme("qingshi_ink")
        self.assertTrue(self.win.has_changes())
        self.assertTrue(self.win.apply())
        self.cfg.restart_server.assert_not_called()
        self.cfg.reload.assert_called_once_with(wait=True)
        self.assertFalse(self.win.has_changes())
        self.assertEqual(self.cfg.weasel_style()["color_scheme"], "qingshi_ink")

    def test_cancel_keeps_phrases_on_disk(self):
        self.phrases.table.select(1)
        self.phrases.pin()
        self.assertTrue(self.win.has_changes())
        self.assertEqual(self.cfg.read_phrases(), self.start)
        self.win.load()
        self.assertEqual(self.phrases.phrases, self.start)
        self.assertFalse(self.win.has_changes())

    def test_phrase_retry_restarts_after_failed_activation(self):
        self.phrases.table.select(0)
        self.phrases.delete()
        self.cfg.restart_server.side_effect = [False, True]
        self.assertFalse(self.win.apply())
        self.assertTrue(self.win.retry)
        self.assertEqual(self.cfg.read_phrases(), self.start[1:])
        self.assertTrue(self.win.apply())
        self.assertEqual(self.cfg.restart_server.call_count, 2)
        self.assertFalse(self.win.retry)

    def test_external_phrase_changes_not_overwritten(self):
        self.phrases.table.select(0)
        self.phrases.delete()
        self.cfg.write_phrases([("外部", "ab")])
        self.assertFalse(self.win.apply())
        self.assertEqual(self.cfg.read_phrases(), [("外部", "ab")])
        self.message.assert_called_once()

    def test_preview_tracks_font_radius_and_layout(self):
        self.common.chk_h.set_checked(False)
        self.win.switch(1)
        page = self.appearance
        page.spin_font._step(1)
        page.spin_round._step(-1)
        page.combo_font.set_by_text("KaiTi")
        for key in self.cfg.SKINS:
            page.pick_theme(key)
            st = page.preview.style
            self.assertEqual(st["color_scheme"], key)
            self.assertEqual((st["horizontal"], st["font_face"], st["font_point"],
                              st["round_corner"]), (False, "KaiTi", 14, 5))

    def test_failed_deploy_never_reports_success(self):
        self.cfg.appearance_needs_deploy.side_effect = [True, False]
        self.cfg.deploy.side_effect = [False, True]
        self.assertFalse(self.win.apply())
        self.cfg.reload.assert_not_called()
        self.assertTrue(self.win.apply())
        self.assertEqual(self.cfg.deploy.call_count, 2)

    def test_invalid_dict_preserves_original(self):
        old = Path(self.cfg.dir) / "wubi86.dict.yaml"
        old.write_bytes(b"original")
        invalid = Path(self.cfg.dir) / "bad.txt"
        invalid.write_bytes(b"zzzz invalid")
        with patch.object(ui, "open_file", return_value=str(invalid)):
            self.dictionary.import_dict()
        self.assertEqual(old.read_bytes(), b"original")
        self.assertFalse(old.with_suffix(".yaml.bak").exists())
        self.cfg.deploy.assert_not_called()

    def test_wizard_preserves_choices_when_going_back(self):
        dialog = wizard.Wizard(self.win, self.cfg)
        self.addCleanup(dialog.close)
        dialog.next()
        dialog.combo_theme.set_by_data("qingshi_dark")
        dialog.spin_page.set_value(5)
        dialog.back()
        dialog.next()
        self.assertEqual(dialog.preview.style["color_scheme"], "qingshi_dark")
        self.assertEqual(dialog.spin_page.value(), 5)

    def test_scroll_offset_is_preserved_during_resize(self):
        self.win.layout_page(self.common, 900, 560)
        self.common.set_offset(64)
        self.win.layout_page(self.common, 920, 570)
        self.assertEqual(self.common.lbl_title.base[1], ui.s(24) - self.common.offset)
        self.win.layout_page(self.common, 1060, 720)
        self.assertEqual(self.common.offset, 0)
        self.assertEqual(self.common.lbl_title.base[1], ui.s(24))

    def test_phrase_validation_and_cleanup(self):
        count = len(ui.BY_HWND)
        dialog = pages.PhraseDialog(self.phrases)
        dialog.word.set_text("青石")
        dialog.code.set_text("gg")
        dialog.submit()
        self.assertIsNone(dialog.result)
        dialog.code.set_text("zz")
        dialog.submit()
        self.assertIsNone(dialog.result)
        dialog.word.set_text("时间:上午")
        dialog.code.set_text("AB")
        dialog.submit()
        self.assertEqual(dialog.result, ("时间:上午", "ab"))
        self.assertEqual(len(ui.BY_HWND), count)
        self.cfg.write_phrases([dialog.result])
        self.assertEqual(self.cfg.read_phrases(), [dialog.result])
