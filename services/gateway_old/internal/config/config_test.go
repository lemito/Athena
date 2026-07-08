package config

import (
	"os"
	"path/filepath"
	"testing"
)

const validYAML = `
server:
  port: 8080
  admin_token_env: "TEST_ADMIN_TOKEN"

auth:
  jwt_secret_env: "TEST_JWT_SECRET"
  jwt_algorithm: "HS256"

services:
  - name: test
    transport: grpc_reflect
    address: "localhost:50051"
    default_timeout_ms: 3000
    routes:
      - path: /test
        method: POST
        target: "test.Service/Method"
        auth_required: true
      - path: /pub
        method: GET
        target: "test.Service/Public"
        auth_required: false
`

func writeTempConfig(t *testing.T, content string) string {
	t.Helper()
	dir := t.TempDir()
	path := filepath.Join(dir, "config.yaml")
	if err := os.WriteFile(path, []byte(content), 0644); err != nil {
		t.Fatal(err)
	}
	return path
}

func TestLoad_Valid(t *testing.T) {
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")

	path := writeTempConfig(t, validYAML)
	cfg, err := Load(path)
	if err != nil {
		t.Fatalf("expected no error, got: %v", err)
	}

	if cfg.Server.Port != 8080 {
		t.Errorf("expected port 8080, got %d", cfg.Server.Port)
	}
	if cfg.Auth.JWTAlgorithm != "HS256" {
		t.Errorf("expected HS256, got %s", cfg.Auth.JWTAlgorithm)
	}
	if len(cfg.Services) != 1 {
		t.Fatalf("expected 1 service, got %d", len(cfg.Services))
	}
	if cfg.Services[0].Routes[0].TimeoutMs != 3000 {
		t.Errorf("expected inherited timeout 3000, got %d", cfg.Services[0].Routes[0].TimeoutMs)
	}
}

func TestLoad_InvalidYAML(t *testing.T) {
	path := writeTempConfig(t, `server: {port: "notanumber"}`)
	_, err := Load(path)
	if err == nil {
		t.Fatal("expected error for invalid YAML")
	}
}

func TestLoad_MissingJWTEnv(t *testing.T) {
	path := writeTempConfig(t, validYAML)
	os.Unsetenv("TEST_JWT_SECRET")
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	os.Unsetenv("TEST_JWT_SECRET")

	_, err := Load(path)
	if err == nil {
		t.Fatal("expected error for missing jwt env")
	}
}

func TestLoad_MissingAdminEnv(t *testing.T) {
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")
	os.Unsetenv("TEST_ADMIN_TOKEN")

	path := writeTempConfig(t, validYAML)
	_, err := Load(path)
	if err == nil {
		t.Fatal("expected error for missing admin env")
	}
}

func TestLoad_Defaults(t *testing.T) {
	t.Setenv("TEST_ADMIN_TOKEN", "admin-secret")
	t.Setenv("TEST_JWT_SECRET", "jwt-secret")

	yaml := `
server:
  admin_token_env: "TEST_ADMIN_TOKEN"
auth:
  jwt_secret_env: "TEST_JWT_SECRET"
services:
  - name: svc
    transport: grpc_reflect
    address: "addr:1234"
    routes:
      - path: /x
        method: GET
        target: "svc/X"
`
	path := writeTempConfig(t, yaml)
	cfg, err := Load(path)
	if err != nil {
		t.Fatalf("expected no error, got: %v", err)
	}

	if cfg.Server.Port != 8080 {
		t.Errorf("expected default port 8080, got %d", cfg.Server.Port)
	}
	if cfg.Auth.JWTAlgorithm != "RS256" {
		t.Errorf("expected default algorithm RS256, got %s", cfg.Auth.JWTAlgorithm)
	}
	if cfg.Services[0].Routes[0].TimeoutMs != 3000 {
		t.Errorf("expected default timeout 3000, got %d", cfg.Services[0].Routes[0].TimeoutMs)
	}
}

func TestValidate_InvalidMethod(t *testing.T) {
	cfg := &GatewayConfig{
		Services: []ServiceConfig{
			{
				Name:             "svc",
				Transport:        "grpc_reflect",
				Address:          "addr:1234",
				DefaultTimeoutMs: 1000,
				Routes: []RouteConfig{
					{Path: "/x", Method: "INVALID", Target: "svc/X"},
				},
			},
		},
	}
	err := cfg.Validate()
	if err == nil {
		t.Fatal("expected error for invalid method")
	}
}

func TestValidate_EmptyAddress(t *testing.T) {
	cfg := &GatewayConfig{
		Services: []ServiceConfig{
			{
				Name:      "svc",
				Transport: "grpc_reflect",
				Routes: []RouteConfig{
					{Path: "/x", Method: "GET", Target: "svc/X"},
				},
			},
		},
	}
	err := cfg.Validate()
	if err == nil {
		t.Fatal("expected error for empty address")
	}
}

func TestValidate_EmptyTarget(t *testing.T) {
	cfg := &GatewayConfig{
		Services: []ServiceConfig{
			{
				Name:             "svc",
				Transport:        "grpc_reflect",
				Address:          "addr:1234",
				DefaultTimeoutMs: 1000,
				Routes: []RouteConfig{
					{Path: "/x", Method: "GET"},
				},
			},
		},
	}
	err := cfg.Validate()
	if err == nil {
		t.Fatal("expected error for empty target")
	}
}

func TestValidate_InvalidTransport(t *testing.T) {
	cfg := &GatewayConfig{
		Services: []ServiceConfig{
			{
				Name:             "svc",
				Transport:        "kafka",
				Address:          "addr:1234",
				DefaultTimeoutMs: 1000,
				Routes: []RouteConfig{
					{Path: "/x", Method: "GET", Target: "svc/X"},
				},
			},
		},
	}
	err := cfg.Validate()
	if err == nil {
		t.Fatal("expected error for invalid transport")
	}
}
