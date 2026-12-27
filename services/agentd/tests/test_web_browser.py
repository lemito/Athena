"""Real Chromium acceptance for the local console; no model is called."""
import os
from pathlib import Path
import shutil
import unittest

import test_web_control as fixture_module

try:
    from playwright.sync_api import sync_playwright, expect
except ImportError:
    sync_playwright = None


@unittest.skipUnless(sync_playwright and shutil.which('google-chrome'), 'requires Playwright and Chrome')
class BrowserUI(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.playwright = sync_playwright().start()
        cls.browser = cls.playwright.chromium.launch(executable_path=shutil.which('google-chrome'),
                                                    headless=True, args=['--no-sandbox', '--disable-dev-shm-usage'])

    @classmethod
    def tearDownClass(cls):
        cls.browser.close()
        cls.playwright.stop()

    def setUp(self):
        self.fixture = fixture_module.WebControl()
        self.fixture.setUp()
        self.context = self.browser.new_context(viewport={'width': 1440, 'height': 1000})
        self.page = self.context.new_page()
        self.errors = []
        self.page.on('pageerror', lambda error: self.errors.append(str(error)))
        self.page.goto(self.fixture.origin + '/#token=' + self.fixture.server.token)
        expect(self.page.locator('#connection-label')).to_have_text('Консоль подключена')

    def tearDown(self):
        self.context.close()
        self.fixture.tearDown()
        self.assertEqual(self.errors, [])

    def screenshot(self, name):
        path = os.getenv('ATHENA_UI_SCREENSHOTS')
        if path:
            Path(path).mkdir(parents=True, exist_ok=True)
            self.page.screenshot(path=str(Path(path) / name), full_page=True)

    def test_start_history_export_and_reload(self):
        self.assertNotIn('token=', self.page.url)
        self.screenshot('agenthub-desktop.png')
        self.page.locator('#task-title').fill('Ревью архитектуры')
        self.page.locator('#prompt').fill('Изучи архитектуру проекта и опиши основные модули.')
        self.page.get_by_role('button', name='Запустить', exact=False).click()
        expect(self.page.locator('#task-state')).to_have_text('Завершена')
        expect(self.page.locator('#events')).to_contain_text('Изучи архитектуру проекта')
        expect(self.page.locator('#events')).to_contain_text('<script>unsafe()</script>')
        self.assertEqual(self.page.locator('#events script').count(), 0)
        self.screenshot('agenthub-task.png')
        with self.page.expect_download() as download:
            self.page.get_by_role('button', name='Экспорт JSON').click()
        self.assertTrue(download.value.suggested_filename.startswith('athena-task-'))
        self.page.reload()
        expect(self.page.locator('.task-row')).to_have_count(1)
        self.page.locator('.task-row').click()
        expect(self.page.locator('#events')).to_contain_text('Result')
        self.page.locator('#task-search').fill('Не существует')
        expect(self.page.locator('.task-row')).to_have_count(0)
        expect(self.page.locator('#list-empty')).to_have_text('Ничего не найдено.')

    def test_stop_from_browser_and_mobile_layout(self):
        self.page.locator('#task-title').fill('Проверка остановки')
        self.page.locator('#prompt').fill('WAIT')
        self.page.locator('#start-task').click()
        expect(self.page.locator('#stop-task')).to_be_enabled()
        expect(self.page.locator('#events')).to_contain_text('WAIT')
        self.page.locator('#stop-task').click()
        expect(self.page.locator('#task-state')).to_have_text('Остановлена')
        self.page.set_viewport_size({'width': 390, 'height': 844})
        self.page.get_by_role('button', name='Новая задача', exact=False).click()
        expect(self.page.locator('#prompt')).to_be_visible()
        self.assertLessEqual(self.page.evaluate('document.documentElement.scrollWidth'), 390)
        self.screenshot('agenthub-mobile.png')

    def test_invalid_project_preserves_draft(self):
        self.page.locator('#prompt').fill('Сохранить этот текст при ошибке')
        self.page.locator('#project').fill('/outside-allowed-roots')
        self.page.locator('#start-task').click()
        expect(self.page.locator('#notice')).to_contain_text('Проверьте каталог')
        expect(self.page.locator('#prompt')).to_have_value('Сохранить этот текст при ошибке')
        expect(self.page.locator('.task-row')).to_have_count(0)

    def test_console_requires_access_link_in_a_new_browser(self):
        self.context.clear_cookies()
        self.page.goto(self.fixture.origin)
        expect(self.page.locator('#access-panel')).to_be_visible()
        expect(self.page.locator('#composer-area')).to_be_hidden()
        expect(self.page.locator('#connection-label')).to_have_text('Нет соединения')


if __name__ == '__main__':
    unittest.main(verbosity=2)
