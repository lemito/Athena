package proxy

import (
	"bytes"
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"sync"
	"testing"
	"time"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/middleware"
	"athena/services/gateway/internal/registry"
	"athena/services/gateway/internal/transport"
	"go.uber.org/zap"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/metadata"
)

type mockInvoker struct {
	fn func(ctx context.Context, target string, payload []byte) ([]byte, error)
}

func (m *mockInvoker) Invoke(ctx context.Context, target string, payload []byte) ([]byte, error) {
	return m.fn(ctx, target, payload)
}

func setupProxy(t *testing.T, invoker transport.Invoker) (*Proxy, *registry.Registry) {
	t.Helper()

	cfg := &config.GatewayConfig{
		Server: config.ServerConfig{Port: 8080},
		Services: []config.ServiceConfig{
			{
				Name:             "test_svc",
				Transport:        "grpc_reflect",
				Address:          "localhost:9999",
				DefaultTimeoutMs: 1000,
				Routes: []config.RouteConfig{
					{
						ServiceName:  "test_svc",
						Path:         "/link",
						Method:       "POST",
						Target:       "test.Test/Create",
						AuthRequired: true,
						TimeoutMs:    1000,
					},
					{
						ServiceName:  "test_svc",
						Path:         "/link/{code}",
						Method:       "GET",
						Target:       "test.Test/Get",
						AuthRequired: false,
						PathParams:   map[string]string{"code": "short_code"},
						TimeoutMs:    1000,
					},
				},
			},
		},
	}

	reg := registry.New()
	if err := reg.LoadFrom(cfg); err != nil {
		t.Fatalf("LoadFrom: %v", err)
	}

	entry := reg.EntryFor("test_svc")
	entry.Invoker = invoker

	return New(reg, zap.NewNop()), reg
}

func setRoute(r *http.Request, route *config.RouteConfig, params map[string]string) *http.Request {
	ctx := middleware.WithRoute(r.Context(), route)
	ctx = middleware.WithPathParams(ctx, params)
	return r.WithContext(ctx)
}

func TestProxy_Success(t *testing.T) {
	invoker := &mockInvoker{
		fn: func(ctx context.Context, target string, payload []byte) ([]byte, error) {
			return []byte(`{"id":"1","long_url":"https://example.com"}`), nil
		},
	}
	proxy, _ := setupProxy(t, invoker)

	req := httptest.NewRequest("POST", "/link", bytes.NewReader([]byte(`{"long_url":"https://example.com"}`)))
	req = setRoute(req, &config.RouteConfig{
		ServiceName: "test_svc",
		Target:      "test.Test/Create",
		TimeoutMs:   1000,
	}, nil)

	rec := httptest.NewRecorder()
	proxy.ServeHTTP(rec, req)

	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d: %s", rec.Code, rec.Body.String())
	}

	var body map[string]interface{}
	json.NewDecoder(rec.Body).Decode(&body)
	if body["id"] != "1" {
		t.Errorf("expected id=1, got %v", body["id"])
	}
}

func TestProxy_NoRoute(t *testing.T) {
	proxy, _ := setupProxy(t, &mockInvoker{})

	req := httptest.NewRequest("GET", "/unknown", nil)
	rec := httptest.NewRecorder()
	proxy.ServeHTTP(rec, req)

	if rec.Code != http.StatusNotFound {
		t.Errorf("expected 404, got %d", rec.Code)
	}
}

func TestProxy_ServiceUnavailable(t *testing.T) {
	proxy, reg := setupProxy(t, nil)
	entry := reg.EntryFor("test_svc")
	entry.Invoker = &mockInvoker{
		fn: func(ctx context.Context, target string, payload []byte) ([]byte, error) {
			return nil, &transport.InvokeError{Code: codes.Internal, Message: "no backend"}
		},
	}

	req := httptest.NewRequest("POST", "/link", bytes.NewReader([]byte(`{}`)))
	req = setRoute(req, &config.RouteConfig{
		ServiceName: "test_svc",
		Target:      "test.Test/Create",
		TimeoutMs:   1000,
	}, nil)

	rec := httptest.NewRecorder()
	proxy.ServeHTTP(rec, req)

	if rec.Code != http.StatusInternalServerError {
		t.Errorf("expected 500, got %d", rec.Code)
	}
}

func TestProxy_PathParamsMerge(t *testing.T) {
	var capturedPayload []byte
	invoker := &mockInvoker{
		fn: func(ctx context.Context, target string, payload []byte) ([]byte, error) {
			capturedPayload = payload
			return []byte(`{"long_url":"https://example.com"}`), nil
		},
	}
	proxy, _ := setupProxy(t, invoker)

	req := httptest.NewRequest("GET", "/link/abc123", nil)
	req = setRoute(req, &config.RouteConfig{
		ServiceName: "test_svc",
		Target:      "test.Test/Get",
		TimeoutMs:   1000,
		PathParams:  map[string]string{"code": "short_code"},
	}, map[string]string{"code": "abc123"})

	rec := httptest.NewRecorder()
	proxy.ServeHTTP(rec, req)

	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d", rec.Code)
	}

	var body map[string]interface{}
	json.Unmarshal(capturedPayload, &body)
	if body["short_code"] != "abc123" {
		t.Errorf("expected short_code=abc123, got %v", body["short_code"])
	}
}

func TestProxy_UserIDInMetadata(t *testing.T) {
	var capturedCtx context.Context
	invoker := &mockInvoker{
		fn: func(ctx context.Context, target string, payload []byte) ([]byte, error) {
			capturedCtx = ctx
			return []byte(`{}`), nil
		},
	}
	proxy, _ := setupProxy(t, invoker)

	req := httptest.NewRequest("POST", "/link", bytes.NewReader([]byte(`{}`)))
	ctx := middleware.WithUserID(req.Context(), "user42")
	req = req.WithContext(ctx)
	req = setRoute(req, &config.RouteConfig{
		ServiceName: "test_svc",
		Target:      "test.Test/Create",
		TimeoutMs:   1000,
	}, nil)

	rec := httptest.NewRecorder()
	proxy.ServeHTTP(rec, req)

	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d", rec.Code)
	}

	md, ok := metadata.FromOutgoingContext(capturedCtx)
	if !ok {
		t.Fatal("expected outgoing metadata")
	}
	if vals := md.Get("x-user-id"); len(vals) == 0 || vals[0] != "user42" {
		t.Errorf("expected x-user-id=user42 in metadata, got %v", vals)
	}
}

func TestProxy_StatusMapping(t *testing.T) {
	tests := []struct {
		name       string
		grpcCode   codes.Code
		httpStatus int
	}{
		{"OK", codes.OK, http.StatusOK},
		{"InvalidArgument", codes.InvalidArgument, http.StatusBadRequest},
		{"Unauthenticated", codes.Unauthenticated, http.StatusUnauthorized},
		{"PermissionDenied", codes.PermissionDenied, http.StatusForbidden},
		{"NotFound", codes.NotFound, http.StatusNotFound},
		{"AlreadyExists", codes.AlreadyExists, http.StatusConflict},
		{"ResourceExhausted", codes.ResourceExhausted, http.StatusTooManyRequests},
		{"Internal", codes.Internal, http.StatusInternalServerError},
		{"Unavailable", codes.Unavailable, http.StatusServiceUnavailable},
		{"DeadlineExceeded", codes.DeadlineExceeded, http.StatusGatewayTimeout},
	}

	for _, tt := range tests {
		t.Run(tt.name, func(t *testing.T) {
			invoker := &mockInvoker{
				fn: func(ctx context.Context, target string, payload []byte) ([]byte, error) {
					return nil, &transport.InvokeError{Code: tt.grpcCode, Message: "test error"}
				},
			}
			proxy, _ := setupProxy(t, invoker)

			req := httptest.NewRequest("POST", "/link", bytes.NewReader([]byte(`{}`)))
			req = setRoute(req, &config.RouteConfig{
				ServiceName: "test_svc",
				Target:      "test.Test/Create",
				TimeoutMs:   1000,
			}, nil)

			rec := httptest.NewRecorder()
			proxy.ServeHTTP(rec, req)

			if rec.Code != tt.httpStatus {
				t.Errorf("expected %d, got %d", tt.httpStatus, rec.Code)
			}
		})
	}
}

func TestProxy_Timeout(t *testing.T) {
	invoker := &mockInvoker{
		fn: func(ctx context.Context, target string, payload []byte) ([]byte, error) {
			select {
			case <-ctx.Done():
				return nil, &transport.InvokeError{Code: codes.DeadlineExceeded, Message: "deadline exceeded"}
			case <-time.After(100 * time.Millisecond):
				return []byte(`{}`), nil
			}
		},
	}
	proxy, _ := setupProxy(t, invoker)

	req := httptest.NewRequest("POST", "/link", bytes.NewReader([]byte(`{}`)))
	req = setRoute(req, &config.RouteConfig{
		ServiceName: "test_svc",
		Target:      "test.Test/Create",
		TimeoutMs:   10,
	}, nil)

	rec := httptest.NewRecorder()
	proxy.ServeHTTP(rec, req)

	if rec.Code != http.StatusGatewayTimeout {
		t.Errorf("expected 504, got %d", rec.Code)
	}
}

func TestProxy_Concurrent(t *testing.T) {
	var mu sync.Mutex
	count := 0
	invoker := &mockInvoker{
		fn: func(ctx context.Context, target string, payload []byte) ([]byte, error) {
			mu.Lock()
			count++
			mu.Unlock()
			return []byte(`{"ok":true}`), nil
		},
	}
	proxy, reg := setupProxy(t, invoker)
	entry := reg.EntryFor("test_svc")

	var wg sync.WaitGroup
	for i := 0; i < 20; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			req := httptest.NewRequest("POST", "/link", bytes.NewReader([]byte(`{}`)))
			req = setRoute(req, &config.RouteConfig{
				ServiceName: "test_svc",
				Target:      "test.Test/Create",
				TimeoutMs:   1000,
			}, nil)
			rec := httptest.NewRecorder()
			proxy.ServeHTTP(rec, req)
			if rec.Code != http.StatusOK {
				t.Errorf("expected 200, got %d", rec.Code)
			}
		}()
	}
	wg.Wait()

	if count != 20 {
		t.Errorf("expected 20 invocations, got %d", count)
	}
	_ = entry
}
