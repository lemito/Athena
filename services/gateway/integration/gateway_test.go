package integration

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/middleware"
	"athena/services/gateway/internal/proxy"
	"athena/services/gateway/internal/registry"
	"athena/services/gateway/internal/router"
	"athena/services/gateway/internal/watcher"
	"github.com/golang-jwt/jwt/v5"
	"github.com/jhump/protoreflect/desc"
	"github.com/jhump/protoreflect/desc/protoparse"
	"github.com/jhump/protoreflect/dynamic"
	"go.uber.org/zap"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/metadata"
	"google.golang.org/grpc/reflection"
	grpcstatus "google.golang.org/grpc/status"
	"google.golang.org/protobuf/reflect/protodesc"
	"google.golang.org/protobuf/reflect/protoregistry"
)

var (
	integrationFD    *desc.FileDescriptor
	createLinkMethod *desc.MethodDescriptor
	followLinkMethod *desc.MethodDescriptor
	deleteLinkMethod *desc.MethodDescriptor
)

func init() {
	parser := protoparse.Parser{
		Accessor: protoparse.FileContentsFromMap(map[string]string{
			"integration_test.proto": `
				syntax = "proto3";
				package integration;

				message Link {
					string id = 1;
					string long_url = 2;
					string short_code = 3;
					string owner_id = 4;
					string created_at = 5;
				}

				message CreateLinkRequest {
					string long_url = 1;
					string user_id = 2;
					optional string custom_alias = 3;
				}

				message CreateLinkResponse {
					Link link = 1;
				}

				message FollowLinkRequest {
					string short_code = 1;
				}

				message FollowLinkResponse {
					string long_url = 1;
				}

				message DeleteLinkRequest {
					string short_code = 1;
					string user_id = 2;
				}

				message DeleteLinkResponse {}

				service LinkShortener {
					rpc CreateLink(CreateLinkRequest) returns (CreateLinkResponse);
					rpc FollowLink(FollowLinkRequest) returns (FollowLinkResponse);
					rpc DeleteLink(DeleteLinkRequest) returns (DeleteLinkResponse);
				}
			`,
		}),
	}

	fds, err := parser.ParseFiles("integration_test.proto")
	if err != nil {
		panic(err)
	}
	integrationFD = fds[0]

	svc := integrationFD.FindService("integration.LinkShortener")
	if svc == nil {
		panic("service not found")
	}
	createLinkMethod = svc.FindMethodByName("CreateLink")
	followLinkMethod = svc.FindMethodByName("FollowLink")
	deleteLinkMethod = svc.FindMethodByName("DeleteLink")

	if createLinkMethod == nil || followLinkMethod == nil || deleteLinkMethod == nil {
		panic("method not found")
	}

	fdp := integrationFD.AsFileDescriptorProto()
	f, err := protodesc.NewFile(fdp, protoregistry.GlobalFiles)
	if err != nil {
		panic(err)
	}
	if err := protoregistry.GlobalFiles.RegisterFile(f); err != nil {
		panic(err)
	}
}

func generateToken(userID string) string {
	claims := jwt.MapClaims{
		"user_id": userID,
		"exp":     time.Now().Add(time.Hour).Unix(),
	}
	token := jwt.NewWithClaims(jwt.SigningMethodHS256, claims)
	s, _ := token.SignedString([]byte("test-secret"))
	return s
}

func extractUserID(ctx context.Context) string {
	md, ok := metadata.FromIncomingContext(ctx)
	if !ok {
		return ""
	}
	vals := md.Get("x-user-id")
	if len(vals) == 0 {
		return ""
	}
	return vals[0]
}

type linkRecord struct {
	ID        string
	LongURL   string
	ShortCode string
	OwnerID   string
	CreatedAt string
}

type mockBackend struct {
	t       *testing.T
	mu      sync.Mutex
	links   map[string]*linkRecord
	counter int
}

func newMockBackend(t *testing.T) *mockBackend {
	return &mockBackend{t: t, links: make(map[string]*linkRecord)}
}

func (b *mockBackend) handleCreateLink(ctx context.Context, dec func(interface{}) error) (interface{}, error) {
	userID := extractUserID(ctx)

	req := dynamic.NewMessage(createLinkMethod.GetInputType())
	if err := dec(req); err != nil {
		return nil, err
	}

	longURL, _ := req.TryGetFieldByName("long_url")

	b.mu.Lock()
	b.counter++
	id := fmt.Sprintf("link_%d", b.counter)
	code := fmt.Sprintf("code_%d", b.counter)
	record := &linkRecord{
		ID:        id,
		LongURL:   fmt.Sprintf("%v", longURL),
		ShortCode: code,
		OwnerID:   userID,
		CreatedAt: time.Now().UTC().Format(time.RFC3339),
	}
	b.links[code] = record
	b.mu.Unlock()

	linkMsg := dynamic.NewMessage(createLinkMethod.GetOutputType().FindFieldByName("link").GetMessageType())
	linkMsg.SetFieldByName("id", record.ID)
	linkMsg.SetFieldByName("long_url", record.LongURL)
	linkMsg.SetFieldByName("short_code", record.ShortCode)
	linkMsg.SetFieldByName("owner_id", record.OwnerID)
	linkMsg.SetFieldByName("created_at", record.CreatedAt)

	resp := dynamic.NewMessage(createLinkMethod.GetOutputType())
	resp.SetFieldByName("link", linkMsg)
	return resp, nil
}

func (b *mockBackend) handleFollowLink(ctx context.Context, dec func(interface{}) error) (interface{}, error) {
	req := dynamic.NewMessage(followLinkMethod.GetInputType())
	if err := dec(req); err != nil {
		return nil, err
	}

	shortCode, _ := req.TryGetFieldByName("short_code")
	code := fmt.Sprintf("%v", shortCode)

	b.mu.Lock()
	record, ok := b.links[code]
	b.mu.Unlock()

	if !ok {
		return nil, grpcstatus.Error(codes.NotFound, "link not found")
	}

	resp := dynamic.NewMessage(followLinkMethod.GetOutputType())
	resp.SetFieldByName("long_url", record.LongURL)
	return resp, nil
}

func (b *mockBackend) handleDeleteLink(ctx context.Context, dec func(interface{}) error) (interface{}, error) {
	userID := extractUserID(ctx)

	req := dynamic.NewMessage(deleteLinkMethod.GetInputType())
	if err := dec(req); err != nil {
		return nil, err
	}

	shortCode, _ := req.TryGetFieldByName("short_code")
	code := fmt.Sprintf("%v", shortCode)

	b.mu.Lock()
	record, ok := b.links[code]
	b.mu.Unlock()

	if !ok {
		return nil, grpcstatus.Error(codes.NotFound, "link not found")
	}

	if record.OwnerID != userID {
		return nil, grpcstatus.Error(codes.PermissionDenied, "not owner")
	}

	b.mu.Lock()
	delete(b.links, code)
	b.mu.Unlock()

	resp := dynamic.NewMessage(deleteLinkMethod.GetOutputType())
	return resp, nil
}

func startMockGRPCServer(t *testing.T) (net.Addr, *mockBackend, func()) {
	t.Helper()

	lis, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("listen: %v", err)
	}

	backend := newMockBackend(t)

	s := grpc.NewServer()
	s.RegisterService(&grpc.ServiceDesc{
		ServiceName: "integration.LinkShortener",
		Methods: []grpc.MethodDesc{
			{
				MethodName: "CreateLink",
				Handler: func(srv interface{}, ctx context.Context, dec func(interface{}) error, interceptor grpc.UnaryServerInterceptor) (interface{}, error) {
					return backend.handleCreateLink(ctx, dec)
				},
			},
			{
				MethodName: "FollowLink",
				Handler: func(srv interface{}, ctx context.Context, dec func(interface{}) error, interceptor grpc.UnaryServerInterceptor) (interface{}, error) {
					return backend.handleFollowLink(ctx, dec)
				},
			},
			{
				MethodName: "DeleteLink",
				Handler: func(srv interface{}, ctx context.Context, dec func(interface{}) error, interceptor grpc.UnaryServerInterceptor) (interface{}, error) {
					return backend.handleDeleteLink(ctx, dec)
				},
			},
		},
		Metadata: integrationFD.AsFileDescriptorProto(),
	}, nil)

	reflection.Register(s)
	go s.Serve(lis)

	return lis.Addr(), backend, func() { s.Stop() }
}

type gatewayHarness struct {
	server     *httptest.Server
	reg        *registry.Registry
	rtr        *router.Router
	cfg        *config.GatewayConfig
	configPath string
}

func writeYAMLConfig(t *testing.T, path, content string) {
	t.Helper()
	if err := os.WriteFile(path, []byte(content), 0644); err != nil {
		t.Fatal(err)
	}
}

func setupGateway(t *testing.T, mockAddr string) *gatewayHarness {
	t.Helper()

	cfg := &config.GatewayConfig{
		Server: config.ServerConfig{
			Port:          0,
			AdminTokenEnv: "GATEWAY_ADMIN_TOKEN",
		},
		Auth: config.AuthConfig{
			JWTSecretEnv: "GATEWAY_JWT_SECRET",
			JWTAlgorithm: "HS256",
		},
		Services: []config.ServiceConfig{
			{
				Name:             "link_short",
				Transport:        "grpc_reflect",
				Address:          mockAddr,
				DefaultTimeoutMs: 5000,
				Routes: []config.RouteConfig{
					{
						ServiceName:  "link_short",
						Path:         "/links",
						Method:       "POST",
						Target:       "integration.LinkShortener/CreateLink",
						AuthRequired: true,
						TimeoutMs:    5000,
					},
					{
						ServiceName:  "link_short",
						Path:         "/links/{code}",
						Method:       "GET",
						Target:       "integration.LinkShortener/FollowLink",
						AuthRequired: false,
						PathParams:   map[string]string{"code": "short_code"},
						TimeoutMs:    5000,
					},
					{
						ServiceName:  "link_short",
						Path:         "/links/{code}",
						Method:       "DELETE",
						Target:       "integration.LinkShortener/DeleteLink",
						AuthRequired: true,
						PathParams:   map[string]string{"code": "short_code"},
						TimeoutMs:    5000,
					},
				},
			},
		},
	}

	logger := zap.NewNop()

	reg := registry.New()
	if err := reg.LoadFrom(cfg); err != nil {
		t.Fatalf("LoadFrom: %v", err)
	}

	proxyHandler := proxy.New(reg, logger)
	jwtHandler := middleware.NewJWTAuthMiddleware(proxyHandler, &cfg.Auth, logger)
	rtr := router.New(jwtHandler)

	configPath := filepath.Join(t.TempDir(), "config.yaml")
	writeYAMLConfig(t, configPath, buildYAMLConfig(mockAddr))

	w := watcher.New(cfg, reg, rtr, logger)
	w.SetConfigPath(configPath)
	rtr.SetAdminHandler(w.AdminHandler())

	rtr.Rebuild(reg.Services())

	server := httptest.NewServer(rtr)

	return &gatewayHarness{
		server:     server,
		reg:        reg,
		rtr:        rtr,
		cfg:        cfg,
		configPath: configPath,
	}
}

func buildYAMLConfig(mockAddr string) string {
	return fmt.Sprintf(`
server:
  port: 0
  admin_token_env: "GATEWAY_ADMIN_TOKEN"
auth:
  jwt_secret_env: "GATEWAY_JWT_SECRET"
  jwt_algorithm: "HS256"
services:
  - name: link_short
    transport: grpc_reflect
    address: "%s"
    default_timeout_ms: 5000
    routes:
      - path: /links
        method: POST
        target: "integration.LinkShortener/CreateLink"
        auth_required: true
      - path: /links/{code}
        method: GET
        target: "integration.LinkShortener/FollowLink"
        auth_required: false
        path_params:
          code: short_code
      - path: /links/{code}
        method: DELETE
        target: "integration.LinkShortener/DeleteLink"
        auth_required: true
        path_params:
          code: short_code
`, mockAddr)
}

func doRequest(t *testing.T, gw *gatewayHarness, method, path string, body string, headers map[string]string) *http.Response {
	t.Helper()

	url := gw.server.URL + path
	var reqBody *bytes.Buffer
	if body != "" {
		reqBody = bytes.NewBufferString(body)
	} else {
		reqBody = bytes.NewBuffer(nil)
	}

	req, err := http.NewRequest(method, url, reqBody)
	if err != nil {
		t.Fatalf("NewRequest: %v", err)
	}
	req.Header.Set("Content-Type", "application/json")
	for k, v := range headers {
		req.Header.Set(k, v)
	}

	resp, err := gw.server.Client().Do(req)
	if err != nil {
		t.Fatalf("Do: %v", err)
	}
	return resp
}

func parseBody(t *testing.T, resp *http.Response) map[string]interface{} {
	t.Helper()
	var result map[string]interface{}
	if err := json.NewDecoder(resp.Body).Decode(&result); err != nil {
		t.Fatalf("decode body: %v", err)
	}
	return result
}

func field(m map[string]interface{}, key string) interface{} {
	// Try camelCase first (protobuf JSON), then snake_case
	if v, ok := m[key]; ok {
		return v
	}
	// Convert snake_case to camelCase
	parts := []rune(key)
	var camel []rune
	nextUpper := false
	for _, r := range parts {
		if r == '_' {
			nextUpper = true
			continue
		}
		if nextUpper {
			camel = append(camel, []rune(string(r - 32))...)
			nextUpper = false
		} else {
			camel = append(camel, r)
		}
	}
	return m[string(camel)]
}

func TestGateway_E2E(t *testing.T) {
	t.Setenv("GATEWAY_JWT_SECRET", "test-secret")
	t.Setenv("GATEWAY_ADMIN_TOKEN", "admin-token")

	mockAddr, _, stopMock := startMockGRPCServer(t)
	defer stopMock()

	gw := setupGateway(t, mockAddr.String())
	defer gw.server.Close()

	t.Run("health", func(t *testing.T) {
		resp := doRequest(t, gw, "GET", "/health", "", nil)
		defer resp.Body.Close()
		if resp.StatusCode != http.StatusOK {
			t.Errorf("expected 200, got %d", resp.StatusCode)
		}
		body := parseBody(t, resp)
		if body["status"] != "ok" {
			t.Errorf("expected status ok, got %v", body["status"])
		}
	})

	t.Run("create_link_authorized", func(t *testing.T) {
		token := generateToken("user42")
		body := `{"long_url":"https://example.com"}`
		resp := doRequest(t, gw, "POST", "/links", body, map[string]string{
			"Authorization": "Bearer " + token,
		})
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusOK {
			t.Errorf("expected 200, got %d", resp.StatusCode)
			return
		}

		result := parseBody(t, resp)
		t.Logf("create_link response: %+v", result)
		link, ok := result["link"].(map[string]interface{})
		if !ok {
			t.Fatal("expected link in response")
		}
		if got := field(link, "owner_id"); got != "user42" {
			t.Errorf("expected owner_id user42, got %v", got)
		}
		if got := field(link, "long_url"); got != "https://example.com" {
			t.Errorf("expected long_url https://example.com, got %v", got)
		}
	})

	t.Run("follow_link_no_auth", func(t *testing.T) {
		resp := doRequest(t, gw, "GET", "/links/code_1", "", nil)
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusOK {
			t.Errorf("expected 200, got %d", resp.StatusCode)
			return
		}

		result := parseBody(t, resp)
		t.Logf("follow_link response: %+v", result)
		if got := field(result, "long_url"); got != "https://example.com" {
			t.Errorf("expected https://example.com, got %v", got)
		}
	})

	t.Run("delete_link_wrong_owner", func(t *testing.T) {
		token := generateToken("other_user")
		resp := doRequest(t, gw, "DELETE", "/links/code_1", "", map[string]string{
			"Authorization": "Bearer " + token,
		})
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusForbidden {
			t.Errorf("expected 403, got %d", resp.StatusCode)
			return
		}

		result := parseBody(t, resp)
		t.Logf("delete_link wrong_owner response: %+v", result)
		if result["error"] == "" {
			t.Error("expected error message")
		}
	})

	t.Run("delete_link_authorized", func(t *testing.T) {
		token := generateToken("user42")
		resp := doRequest(t, gw, "DELETE", "/links/code_1", "", map[string]string{
			"Authorization": "Bearer " + token,
		})
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusOK {
			t.Errorf("expected 200, got %d", resp.StatusCode)
		}
	})

	t.Run("follow_link_not_found", func(t *testing.T) {
		resp := doRequest(t, gw, "GET", "/links/nonexistent", "", nil)
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusNotFound {
			t.Errorf("expected 404, got %d", resp.StatusCode)
		}
	})

	t.Run("create_link_unauthorized", func(t *testing.T) {
		body := `{"long_url":"https://example.com"}`
		resp := doRequest(t, gw, "POST", "/links", body, nil)
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusUnauthorized {
			t.Errorf("expected 401, got %d", resp.StatusCode)
		}
	})

	t.Run("unknown_route", func(t *testing.T) {
		resp := doRequest(t, gw, "GET", "/unknown", "", nil)
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusNotFound {
			t.Errorf("expected 404, got %d", resp.StatusCode)
		}
	})

	t.Run("user_id_in_metadata", func(t *testing.T) {
		token := generateToken("meta_user")
		body := `{"long_url":"https://metadata-test.com"}`
		resp := doRequest(t, gw, "POST", "/links", body, map[string]string{
			"Authorization": "Bearer " + token,
		})
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusOK {
			t.Errorf("expected 200, got %d", resp.StatusCode)
			return
		}

		result := parseBody(t, resp)
		t.Logf("metadata response: %+v", result)
		link, ok := result["link"].(map[string]interface{})
		if !ok {
			t.Fatal("expected link in response")
		}
		if got := field(link, "owner_id"); got != "meta_user" {
			t.Errorf("expected owner_id meta_user, got %v", got)
		}
	})

	t.Run("reload_valid_config", func(t *testing.T) {
		newYAML := fmt.Sprintf(`
server:
  port: 0
  admin_token_env: "GATEWAY_ADMIN_TOKEN"
auth:
  jwt_secret_env: "GATEWAY_JWT_SECRET"
  jwt_algorithm: "HS256"
services:
  - name: link_short
    transport: grpc_reflect
    address: "%s"
    default_timeout_ms: 5000
    routes:
      - path: /links
        method: POST
        target: "integration.LinkShortener/CreateLink"
        auth_required: true
      - path: /links/{code}
        method: GET
        target: "integration.LinkShortener/FollowLink"
        auth_required: false
        path_params:
          code: short_code
      - path: /links/{code}
        method: DELETE
        target: "integration.LinkShortener/DeleteLink"
        auth_required: true
        path_params:
          code: short_code
      - path: /ping
        method: GET
        target: "integration.LinkShortener/FollowLink"
        auth_required: false
`, mockAddr.String())

		writeYAMLConfig(t, gw.configPath, newYAML)

		resp := doRequest(t, gw, "POST", "/admin/reload", "", map[string]string{
			"X-Admin-Token": "admin-token",
		})
		defer resp.Body.Close()

		body := parseBody(t, resp)
		if resp.StatusCode != http.StatusOK {
			t.Errorf("admin reload expected 200, got %d: %+v", resp.StatusCode, body)
			return
		}

		services := gw.reg.Services()
		found := false
		for _, svc := range services {
			for _, r := range svc.Routes {
				if r.Path == "/ping" {
					found = true
				}
			}
		}
		if !found {
			t.Fatal("/ping route not found in registry after reload")
		}

		resp2 := doRequest(t, gw, "GET", "/ping", "", nil)
		defer resp2.Body.Close()
		body2 := parseBody(t, resp2)
		if body2["error"] == "not found" && resp2.StatusCode == http.StatusNotFound {
			t.Errorf("route /ping was not registered (got router's generic 404)")
		}
	})

	t.Run("reload_invalid_config", func(t *testing.T) {
		writeYAMLConfig(t, gw.configPath, `server: {port: "notanumber"}`)

		resp := doRequest(t, gw, "POST", "/admin/reload", "", map[string]string{
			"X-Admin-Token": "admin-token",
		})
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusBadRequest {
			body := parseBody(t, resp)
			t.Errorf("expected 400 for invalid config, got %d: %+v", resp.StatusCode, body)
		}

		resp2 := doRequest(t, gw, "POST", "/links", "", map[string]string{
			"Authorization": "Bearer " + generateToken("user42"),
		})
		defer resp2.Body.Close()
		if resp2.StatusCode != http.StatusOK {
			t.Errorf("expected old routes still working after invalid reload, got %d", resp2.StatusCode)
		}
	})

	t.Run("reload_admin_wrong_token", func(t *testing.T) {
		resp := doRequest(t, gw, "POST", "/admin/reload", "", map[string]string{
			"X-Admin-Token": "wrong-token",
		})
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusUnauthorized {
			t.Errorf("expected 401 for wrong admin token, got %d", resp.StatusCode)
		}
	})

	t.Run("reload_admin_wrong_method", func(t *testing.T) {
		resp := doRequest(t, gw, "GET", "/admin/reload", "", nil)
		defer resp.Body.Close()

		if resp.StatusCode != http.StatusMethodNotAllowed {
			t.Errorf("expected 405 for GET admin/reload, got %d", resp.StatusCode)
		}
	})
}
