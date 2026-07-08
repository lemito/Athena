package middleware

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"

	"athena/services/gateway/internal/config"
	"github.com/golang-jwt/jwt/v5"
	"go.uber.org/zap"
)

func generateHS256Token(secret, userID string, exp time.Time) string {
	claims := jwt.MapClaims{
		"user_id": userID,
		"exp":     exp.Unix(),
	}
	token := jwt.NewWithClaims(jwt.SigningMethodHS256, claims)
	s, _ := token.SignedString([]byte(secret))
	return s
}

func TestJWT_ValidToken(t *testing.T) {
	t.Setenv("TEST_JWT_SECRET", "supersecret")
	cfg := &config.AuthConfig{JWTSecretEnv: "TEST_JWT_SECRET", JWTAlgorithm: "HS256"}
	token := generateHS256Token("supersecret", "user42", time.Now().Add(time.Hour))

	nextCalled := false
	next := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		nextCalled = true
		if uid := UserIDFromContext(r.Context()); uid != "user42" {
			t.Errorf("expected user_id user42, got %s", uid)
		}
		w.WriteHeader(http.StatusOK)
	})

	handler := NewJWTAuthMiddleware(next, cfg, zap.NewNop())

	req := httptest.NewRequest("GET", "/test", nil)
	req = req.WithContext(WithRoute(req.Context(), &config.RouteConfig{AuthRequired: true}))
	req.Header.Set("Authorization", "Bearer "+token)
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)

	if !nextCalled {
		t.Error("next handler was not called")
	}
	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d", rec.Code)
	}
}

func TestJWT_ExpiredToken(t *testing.T) {
	t.Setenv("TEST_JWT_SECRET", "supersecret")
	cfg := &config.AuthConfig{JWTSecretEnv: "TEST_JWT_SECRET", JWTAlgorithm: "HS256"}
	token := generateHS256Token("supersecret", "user42", time.Now().Add(-time.Hour))

	nextCalled := false
	handler := NewJWTAuthMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		nextCalled = true
	}), cfg, zap.NewNop())

	req := httptest.NewRequest("GET", "/test", nil)
	req = req.WithContext(WithRoute(req.Context(), &config.RouteConfig{AuthRequired: true}))
	req.Header.Set("Authorization", "Bearer "+token)
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)

	if nextCalled {
		t.Error("next handler should not be called for expired token")
	}
	if rec.Code != http.StatusUnauthorized {
		t.Errorf("expected 401, got %d", rec.Code)
	}

	var body map[string]string
	json.NewDecoder(rec.Body).Decode(&body)
	if body["error"] != "unauthorized" {
		t.Errorf("expected error 'unauthorized', got %q", body["error"])
	}
}

func TestJWT_NoHeader_ProtectedRoute(t *testing.T) {
	t.Setenv("TEST_JWT_SECRET", "supersecret")
	cfg := &config.AuthConfig{JWTSecretEnv: "TEST_JWT_SECRET", JWTAlgorithm: "HS256"}

	handler := NewJWTAuthMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		t.Error("next should not be called")
	}), cfg, zap.NewNop())

	req := httptest.NewRequest("GET", "/test", nil)
	req = req.WithContext(WithRoute(req.Context(), &config.RouteConfig{AuthRequired: true}))
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)

	if rec.Code != http.StatusUnauthorized {
		t.Errorf("expected 401, got %d", rec.Code)
	}
}

func TestJWT_NoHeader_PublicRoute(t *testing.T) {
	t.Setenv("TEST_JWT_SECRET", "supersecret")
	cfg := &config.AuthConfig{JWTSecretEnv: "TEST_JWT_SECRET", JWTAlgorithm: "HS256"}

	nextCalled := false
	handler := NewJWTAuthMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		nextCalled = true
		w.WriteHeader(http.StatusOK)
	}), cfg, zap.NewNop())

	req := httptest.NewRequest("GET", "/pub", nil)
	req = req.WithContext(WithRoute(req.Context(), &config.RouteConfig{AuthRequired: false}))
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)

	if !nextCalled {
		t.Error("next handler should be called for public route")
	}
	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d", rec.Code)
	}
}

func TestJWT_MissingRouteInContext(t *testing.T) {
	t.Setenv("TEST_JWT_SECRET", "supersecret")
	cfg := &config.AuthConfig{JWTSecretEnv: "TEST_JWT_SECRET", JWTAlgorithm: "HS256"}

	nextCalled := false
	handler := NewJWTAuthMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		nextCalled = true
		w.WriteHeader(http.StatusOK)
	}), cfg, zap.NewNop())

	req := httptest.NewRequest("GET", "/test", nil)
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)

	if !nextCalled {
		t.Error("next handler should be called when no route in context")
	}
}

func TestLogger_LogsRequest(t *testing.T) {
	logger, _ := zap.NewDevelopment()
	handler := NewLoggerMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.WriteHeader(http.StatusOK)
	}), logger)

	req := httptest.NewRequest("GET", "/test", nil)
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)

	if rec.Code != http.StatusOK {
		t.Errorf("expected 200, got %d", rec.Code)
	}
}

type testLogSink struct {
	entries []string
}

func TestLogger_CapturesErrorStatus(t *testing.T) {
	logger, _ := zap.NewDevelopment()
	handler := NewLoggerMiddleware(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.WriteHeader(http.StatusNotFound)
	}), logger)

	req := httptest.NewRequest("GET", "/notfound", nil)
	rec := httptest.NewRecorder()
	handler.ServeHTTP(rec, req)

	if rec.Code != http.StatusNotFound {
		t.Errorf("expected 404, got %d", rec.Code)
	}
}
