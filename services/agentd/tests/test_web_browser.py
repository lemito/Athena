"""Real Chromium acceptance for the local console; no model is called."""
import os
import json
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
        self.page.locator('#task-diagnostics summary').click()
        expect(self.page.locator('#diagnostics-list')).to_contain_text('Доставка · нет данных')
        self.page.locator('#refresh-diagnostics').click()
        with self.page.expect_download() as download:
            self.page.locator('#export-diagnostics').click()
        report = json.loads(download.value.path().read_text())
        self.assertEqual(download.value.suggested_filename, f"athena-diagnostics-{report['task_id']}.json")
        self.assertEqual(report['event_count'], 2)
        self.assertIsNone(report['delivery'])
        for private in ('Ревью архитектуры', 'Изучи архитектуру', 'unsafe()'):
            self.assertNotIn(private, json.dumps(report, ensure_ascii=False))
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
        self.page.evaluate('sessionStorage.clear()')
        self.page.goto(self.fixture.origin)
        expect(self.page.locator('#access-panel')).to_be_visible()
        expect(self.page.locator('#composer-area')).to_be_hidden()
        expect(self.page.locator('#connection-label')).to_have_text('Нет соединения')

    def test_unconfirmed_request_keeps_id_and_draft_across_reload(self):
        sent = []
        def lose_request(route):
            sent.append(route.request.post_data_json)
            route.abort()
        self.page.route('**/api/local/tasks', lose_request)
        self.page.locator('#prompt').fill('Retry exactly once')
        self.page.locator('#start-task').click()
        expect(self.page.locator('#notice')).to_contain_text('Текст задания сохранён')
        self.page.unroute('**/api/local/tasks', lose_request)
        self.page.reload()
        expect(self.page.locator('#prompt')).to_have_value('Retry exactly once')
        with self.page.expect_request(lambda request: request.method == 'POST' and request.url.endswith('/api/local/tasks')) as retried:
            self.page.locator('#start-task').click()
        self.assertEqual(retried.value.post_data_json, sent[0])
        expect(self.page.locator('#task-state')).to_have_text('Завершена')
        expect(self.page.locator('.task-row')).to_have_count(1)

    def test_lost_creation_response_is_reconciled_with_history(self):
        def lose_response(route):
            route.fetch()
            route.abort()
        self.page.route('**/api/local/tasks', lose_response)
        self.page.locator('#prompt').fill('Already accepted')
        self.page.locator('#start-task').click()
        expect(self.page.locator('#notice')).to_contain_text('Текст задания сохранён')
        self.page.unroute('**/api/local/tasks', lose_response)
        self.page.reload()
        expect(self.page.locator('.task-row')).to_have_count(1)
        expect(self.page.locator('#events')).to_contain_text('Already accepted')
        self.assertIsNone(self.page.evaluate("sessionStorage.getItem('athena-pending-submission')"))

    def test_skill_insertion_preserves_subproject(self):
        project = self.fixture.project / 'subproject'
        skill = project / '.agents/skills/local'
        skill.mkdir(parents=True)
        (skill / 'SKILL.md').write_text('---\nname: local\ndescription: Local skill\n---\n')
        self.page.locator('#project').fill(str(project))
        self.page.locator('[data-settings="skills"]').click()
        self.page.get_by_role('button', name='Вставить $local').click()
        expect(self.page.locator('#project')).to_have_value(str(project))
        self.page.locator('#start-task').click()
        expect(self.page.locator('#task-state')).to_have_text('Завершена')
        self.assertEqual(self.fixture.server.tasks.rows()[0]['project'], str(project))
        self.page.click('#task-configuration summary')
        expect(self.page.locator('#configuration-list')).to_contain_text('$local')
        expect(self.page.locator('#configuration-list')).to_contain_text('Продолжение — нет')

    def test_profiles_skills_and_mcp_controls(self):
        skill = self.fixture.project / '.agents/skills/review'
        skill.mkdir(parents=True)
        (skill / 'SKILL.md').write_text('---\nname: review\ndescription: Review the project changes.\n---\nPrivate skill body\n')
        original = '[mcp_servers.fixture]\ncommand="/nonexistent-fixture"\n[mcp_servers.fixture.env]\nTOKEN="PRIVATE_BROWSER_FIXTURE_TOKEN"\n'
        config = self.fixture.codex_home / 'config.toml'
        config.write_text(original)
        self.page.locator('[data-settings="agents"]').click()
        expect(self.page.locator('#agent-settings')).to_be_visible()
        self.page.locator('#new-profile').click()
        expect(self.page.locator('#config-files')).to_contain_text(str(config))
        self.page.locator('#profile-name').fill('Ревью проекта')
        self.page.locator('#profile-model-input').fill('fixture-model')
        self.page.locator('#save-profile').click()
        expect(self.page.locator('#settings-notice')).to_contain_text('Профиль сохранён')
        self.screenshot('agenthub-profiles.png')
        self.page.locator('[data-settings-tab="mcp"]').click()
        checkbox = self.page.get_by_role('checkbox', name='Блокировать MCP fixture')
        expect(checkbox).to_be_enabled()
        checkbox.check()
        self.page.locator('#save-profile').click()
        expect(self.page.locator('#profile-version')).to_have_text('Версия 2')
        expect(checkbox).to_be_enabled()
        self.screenshot('agenthub-mcp.png')
        self.assertNotIn('PRIVATE_BROWSER_FIXTURE_TOKEN', self.page.content())
        self.page.locator('#close-settings').click()
        expect(self.page.locator('#profile-model')).to_have_text('fixture-model')

        expect(self.page.locator('#profile-mcp-count')).to_have_text('1')
        self.page.locator('#prompt').fill('Review this fixture')
        self.page.locator('#start-task').click()
        expect(self.page.locator('#task-state')).to_have_text('Завершена')
        self.page.click('#task-configuration summary')
        expect(self.page.locator('#configuration-list')).to_contain_text('MCP fixture · заблокирован профилем')
        self.assertNotIn('PRIVATE_BROWSER_FIXTURE_TOKEN', self.page.content())
        self.page.locator('[data-settings="agents"]').click()
        self.page.locator('#profile-model-input').fill('changed-model')
        self.page.locator('#save-profile').click()
        expect(self.page.locator('#settings-notice')).to_contain_text('Профиль сохранён')
        self.page.locator('#close-settings').click()
        expect(self.page.locator('#profile-model')).to_have_text('fixture-model')
        self.page.locator('[data-settings="skills"]').click()
        expect(self.page.locator('#skill-catalog')).to_contain_text('review')
        self.screenshot('agenthub-skills.png')
        self.page.get_by_role('button', name='Вставить $review').click()
        expect(self.page.locator('#prompt')).to_have_value('$review\n\n')
        expect(self.page.locator('#profile-model')).to_have_text('changed-model')
        self.assertEqual(config.read_text(), original)
        self.page.set_viewport_size({'width': 390, 'height': 844})
        self.page.locator('[data-settings="agents"]').click()
        expect(self.page.locator('#profile-name')).to_be_visible()
        self.assertLessEqual(self.page.evaluate('document.documentElement.scrollWidth'), 390)
        self.screenshot('agenthub-profiles-mobile.png')
        self.page.once('dialog', lambda dialog: dialog.accept())
        self.page.locator('#delete-profile').click()
        expect(self.page.locator('#settings-notice')).to_contain_text('Профиль удалён')
        self.page.locator('#close-settings').click()
        expect(self.page.locator('#profile-model')).to_have_text('По настройкам Codex')
        self.page.locator('.task-row').click()
        expect(self.page.locator('#profile-model')).to_have_text('fixture-model')

    def test_legacy_history_does_not_claim_current_profile_settings(self):
        task = self.fixture.start()
        task = self.fixture.wait_task(task['id'], {'completed'})
        task['run_profile'] = {}
        def legacy_page(route):
            route.fulfill(status=200, content_type='application/json', body=json.dumps({'items': [task]}))
        self.page.route('**/api/local/tasks', legacy_page)
        self.page.reload()
        expect(self.page.locator('.task-row')).to_have_count(1)
        self.page.locator('.task-row').click()
        expect(self.page.locator('#profile-model')).to_have_text('Не зафиксирована')
        expect(self.page.locator('#profile-mcp-count')).to_have_text('Не зафиксировано')


if __name__ == '__main__':
    unittest.main(verbosity=2)
