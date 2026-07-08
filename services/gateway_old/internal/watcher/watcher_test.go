package watcher

import (
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
	"time"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/registry"
	"athena/services/gateway/internal/router"
	"go.uber.org/zap"
)

func setupWatcherTest(t *testing.T) (*config.GatewayConfig, *registry.Registry, *router.Router, *zap.Logger) {
	t.Helper()

	cfg := &config.GatewayConfig{
		Server: config.ServerConfig{
			Port:          8080,
			AdminTokenEnv: "TEST_ADMIN_TOKEN",
		},
		Auth: config.AuthConfig{
			JWTSecretEnv: "TEST_JWT_SECRET",
			JWTAlgorithm: "HS256",
		},
		Services: []config.ServiceConfig{
			{
				Name:             "svc",
				Transport:        "rest",
				Address:          "addr:1",
				DefaultTimeoutMs: 1000,
				Routes: []config.RouteConfig{
					{ServiceName: "svc", Path: "/a", Method: "GET", Target: "svc/A", TimeoutMs: 1000},
				},
			},
		},
	}

	reg := registry.New()
	if err := reg.LoadFrom(cfg); err != nil {
		t.Fatalf("LoadFrom: %v", err)
	}

	rtr := router.New(nil)
	rtr.Rebuild(reg.Services())

	logger, _ := zap.NewDevelopment()
	return cfg, reg, rtr, logger
}

func writeConfig(t *testing.T, dir, content string) string {
	t.Helper()
	path := filepath.Join(dir, "config.yaml")
	if err := os.WriteFile(path, []byte(content), 0644); err != nil {
		t.Fatal(err)
	}
	return path
}

func TestAdminHandler_ValidToken(t *testing.T) {
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")

	cfg, reg, rtr, logger := setupWatcherTest(t)

	w := New(cfg, reg, rtr, logger)

	yaml := `
server:
  admin_token_env: "TEST_ADMIN_TOKEN"
auth:
  jwt_secret_env: "TEST_JWT_SECRET"
services:
  - name: svc
    transport: rest
    address: "addr:1"
    default_timeout_ms: 1000
    routes:
      - path: /b
        method: POST
        target: "svc/B"
`
	dir := t.TempDir()
	w.configPath = writeConfig(t, dir, yaml)

	handler := w.AdminHandler()

	req := httptest.NewRequest("POST", "/admin/reload", nil)
	req.Header.Set("X-Admin-Token", "admin-secret")
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)

	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d: %s", rec.Code, rec.Body.String())
	}

	entries := reg.Services()
	if len(entries) != 1 {
		t.Fatalf("expected 1 entry after reload, got %d", len(entries))
	}
	if len(entries[0].Routes) != 1 || entries[0].Routes[0].Path != "/b" {
		t.Errorf("expected route /b, got %+v", entries[0].Routes)
	}
}

func TestAdminHandler_InvalidToken(t *testing.T) {
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")

	cfg, reg, rtr, logger := setupWatcherTest(t)
	w := New(cfg, reg, rtr, logger)

	req := httptest.NewRequest("POST", "/admin/reload", nil)
	req.Header.Set("X-Admin-Token", "wrong-token")
	rec := httptest.NewRecorder()
	w.AdminHandler().ServeHTTP(rec, req)

	if rec.Code != http.StatusUnauthorized {
		t.Errorf("expected 401, got %d", rec.Code)
	}

	var body map[string]string
	json.NewDecoder(rec.Body).Decode(&body)
	if body["error"] != "unauthorized" {
		t.Errorf("expected 'unauthorized', got %q", body["error"])
	}
}

func TestAdminHandler_NoToken(t *testing.T) {
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")

	cfg, reg, rtr, logger := setupWatcherTest(t)
	w := New(cfg, reg, rtr, logger)

	req := httptest.NewRequest("POST", "/admin/reload", nil)
	rec := httptest.NewRecorder()
	w.AdminHandler().ServeHTTP(rec, req)

	if rec.Code != http.StatusUnauthorized {
		t.Errorf("expected 401, got %d", rec.Code)
	}
}

func TestAdminHandler_InvalidConfig(t *testing.T) {
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")

	cfg, reg, rtr, logger := setupWatcherTest(t)
	w := New(cfg, reg, rtr, logger)

	dir := t.TempDir()
	w.configPath = writeConfig(t, dir, `server: {port: "notanumber"}`)

	req := httptest.NewRequest("POST", "/admin/reload", nil)
	req.Header.Set("X-Admin-Token", "admin-secret")
	rec := httptest.NewRecorder()
	w.AdminHandler().ServeHTTP(rec, req)

	if rec.Code != http.StatusBadRequest {
		t.Errorf("expected 400, got %d", rec.Code)
	}
}

func TestAdminHandler_WrongMethod(t *testing.T) {
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")

	cfg, reg, rtr, logger := setupWatcherTest(t)
	w := New(cfg, reg, rtr, logger)

	req := httptest.NewRequest("GET", "/admin/reload", nil)
	rec := httptest.NewRecorder()
	w.AdminHandler().ServeHTTP(rec, req)

	if rec.Code != http.StatusMethodNotAllowed {
		t.Errorf("expected 405, got %d", rec.Code)
	}
}

func TestWatcher_FileChange(t *testing.T) {
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")

	cfg, reg, rtr, logger := setupWatcherTest(t)

	yaml := `
server:
  admin_token_env: "TEST_ADMIN_TOKEN"
auth:
  jwt_secret_env: "TEST_JWT_SECRET"
services:
  - name: svc
    transport: rest
    address: "addr:1"
    default_timeout_ms: 1000
    routes:
      - path: /a
        method: GET
        target: "svc/A"
`
	dir := t.TempDir()
	configPath := writeConfig(t, dir, yaml)

	w := New(cfg, reg, rtr, logger)
	w.configPath = configPath

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	if err := w.Start(ctx); err != nil {
		t.Fatalf("Start: %v", err)
	}

	time.Sleep(100 * time.Millisecond)

	newYaml := `
server:
  admin_token_env: "TEST_ADMIN_TOKEN"
auth:
  jwt_secret_env: "TEST_JWT_SECRET"
services:
  - name: svc
    transport: rest
    address: "addr:1"
    default_timeout_ms: 1000
    routes:
      - path: /b
        method: POST
        target: "svc/B"
`
	if err := os.WriteFile(configPath, []byte(newYaml), 0644); err != nil {
		t.Fatalf("write config: %v", err)
	}

	time.Sleep(1200 * time.Millisecond)

	entries := reg.Services()
	found := false
	for _, e := range entries {
		for _, r := range e.Routes {
			if r.Path == "/b" {
				found = true
			}
		}
	}
	if !found {
		t.Error("expected route /b after reload")
	}
}

func TestDiffServices(t *testing.T) {
	logger, _ := zap.NewDevelopment()

	oldCfg := &config.GatewayConfig{
		Services: []config.ServiceConfig{
			{Name: "svc1"},
			{Name: "svc2"},
		},
	}
	newCfg := &config.GatewayConfig{
		Services: []config.ServiceConfig{
			{Name: "svc1", Routes: []config.RouteConfig{{Path: "/new"}}},
			{Name: "svc3"},
		},
	}

	diffServices(oldCfg, newCfg, logger)
}
