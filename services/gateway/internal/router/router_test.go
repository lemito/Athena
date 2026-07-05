package router

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"testing"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/middleware"
	"athena/services/gateway/internal/registry"
)

func TestRouter_MatchRoute(t *testing.T) {
	var capturedRoute string
	next := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		route := middleware.RouteFromContext(r.Context())
		if route != nil {
			capturedRoute = route.Target
		}
		w.Header().Set("Content-Type", "application/json")
		w.WriteHeader(http.StatusOK)
		json.NewEncoder(w).Encode(map[string]string{"ok": "true"})
	})

	r := New(next)
	r.Rebuild([]*registry.ServiceEntry{
		{
			Config: config.ServiceConfig{Name: "svc"},
			Routes: []config.RouteConfig{
				{Path: "/links", Method: "POST", Target: "svc/CreateLink", AuthRequired: true, TimeoutMs: 1000},
				{Path: "/links/{code}", Method: "GET", Target: "svc/FollowLink", AuthRequired: false, PathParams: map[string]string{"code": "short_code"}, TimeoutMs: 1000},
			},
		},
	})

	tests := []struct {
		name       string
		method     string
		path       string
		wantStatus int
		wantRoute  string
	}{
		{"POST /links", "POST", "/links", http.StatusOK, "svc/CreateLink"},
		{"GET /links", "GET", "/links", http.StatusMethodNotAllowed, ""},
		{"GET /links/abc123", "GET", "/links/abc123", http.StatusOK, "svc/FollowLink"},
		{"DELETE /links/abc123", "DELETE", "/links/abc123", http.StatusMethodNotAllowed, ""},
	}

	for _, tt := range tests {
		t.Run(tt.name, func(t *testing.T) {
			capturedRoute = ""
			req := httptest.NewRequest(tt.method, tt.path, nil)
			rec := httptest.NewRecorder()
			r.ServeHTTP(rec, req)

			if rec.Code != tt.wantStatus {
				t.Errorf("expected status %d, got %d", tt.wantStatus, rec.Code)
			}
			if tt.wantRoute != "" && capturedRoute != tt.wantRoute {
				t.Errorf("expected route %q, got %q", tt.wantRoute, capturedRoute)
			}
		})
	}
}

func TestRouter_PathParams(t *testing.T) {
	var capturedParams map[string]string
	next := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		capturedParams = middleware.PathParamsFromContext(r.Context())
		w.Header().Set("Content-Type", "application/json")
		w.WriteHeader(http.StatusOK)
		json.NewEncoder(w).Encode(map[string]interface{}{
			"path_params": capturedParams,
		})
	})

	r := New(next)
	r.Rebuild([]*registry.ServiceEntry{
		{
			Config: config.ServiceConfig{Name: "svc"},
			Routes: []config.RouteConfig{
				{Path: "/links/{code}", Method: "GET", Target: "svc/FollowLink", PathParams: map[string]string{"code": "short_code"}, TimeoutMs: 1000},
			},
		},
	})

	req := httptest.NewRequest("GET", "/links/abc123", nil)
	rec := httptest.NewRecorder()
	r.ServeHTTP(rec, req)

	if rec.Code != http.StatusOK {
		t.Fatalf("expected 200, got %d", rec.Code)
	}

	var body map[string]interface{}
	if err := json.NewDecoder(rec.Body).Decode(&body); err != nil {
		t.Fatalf("failed to decode response: %v", err)
	}

	params, ok := body["path_params"].(map[string]interface{})
	if !ok {
		t.Fatal("expected path_params in response")
	}
	if params["code"] != "abc123" {
		t.Errorf("expected code=abc123, got %v", params["code"])
	}
}

func TestRouter_NotFound(t *testing.T) {
	r := New(nil)
	req := httptest.NewRequest("GET", "/nonexistent", nil)
	rec := httptest.NewRecorder()
	r.ServeHTTP(rec, req)

	if rec.Code != http.StatusNotFound {
		t.Errorf("expected 404, got %d", rec.Code)
	}

	var body map[string]string
	json.NewDecoder(rec.Body).Decode(&body)
	if body["error"] != "not found" {
		t.Errorf("expected 'not found', got %q", body["error"])
	}
}

func TestRouter_HealthAlwaysOK(t *testing.T) {
	r := New(nil)
	req := httptest.NewRequest("GET", "/health", nil)
	rec := httptest.NewRecorder()
	r.ServeHTTP(rec, req)

	if rec.Code != http.StatusOK {
		t.Errorf("expected 200 for /health, got %d", rec.Code)
	}

	var body map[string]string
	json.NewDecoder(rec.Body).Decode(&body)
	if body["status"] != "ok" {
		t.Errorf("expected status=ok, got %q", body["status"])
	}
}

func TestRouter_NilMuxReturnsNotFound(t *testing.T) {
	r := New(nil)
	req := httptest.NewRequest("GET", "/any", nil)
	rec := httptest.NewRecorder()
	r.ServeHTTP(rec, req)

	if rec.Code != http.StatusNotFound {
		t.Errorf("expected 404 when mux is nil, got %d", rec.Code)
	}
}

func TestRouter_NoNextHandlerWritesRouteInfo(t *testing.T) {
	r := New(nil)
	r.Rebuild([]*registry.ServiceEntry{
		{
			Config: config.ServiceConfig{Name: "svc"},
			Routes: []config.RouteConfig{
				{Path: "/test", Method: "POST", Target: "svc/DoIt", TimeoutMs: 1000},
			},
		},
	})

	req := httptest.NewRequest("POST", "/test", nil)
	rec := httptest.NewRecorder()
	r.ServeHTTP(rec, req)

	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d", rec.Code)
	}

	var body map[string]interface{}
	json.NewDecoder(rec.Body).Decode(&body)
	if body["route"] != "svc/DoIt" {
		t.Errorf("expected route svc/DoIt, got %v", body["route"])
	}
}

func TestRouter_AdminReloadHandler(t *testing.T) {
	r := New(nil)

	adminCalled := false
	r.SetAdminHandler(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		adminCalled = true
		w.WriteHeader(http.StatusOK)
	}))

	req := httptest.NewRequest("POST", "/admin/reload", nil)
	rec := httptest.NewRecorder()
	r.ServeHTTP(rec, req)

	if !adminCalled {
		t.Error("admin handler should have been called")
	}
	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d", rec.Code)
	}
}
