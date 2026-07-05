package proxy

import (
	"context"
	"encoding/json"
	"io"
	"net/http"
	"time"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/middleware"
	"athena/services/gateway/internal/registry"
	"athena/services/gateway/internal/transport"
	"go.uber.org/zap"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/metadata"
)

type Proxy struct {
	registry *registry.Registry
	logger   *zap.Logger
}

func New(reg *registry.Registry, logger *zap.Logger) *Proxy {
	return &Proxy{registry: reg, logger: logger}
}

func (p *Proxy) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "application/json")

	route, pathParams := middleware.RouteAndParamsFromRequest(r)
	if route == nil {
		middleware.WriteError(w, http.StatusNotFound, "not found")
		return
	}

	entry := p.registry.EntryFor(route.ServiceName)
	if entry == nil || entry.Invoker == nil {
		middleware.WriteError(w, http.StatusServiceUnavailable, "service unavailable")
		return
	}

	entry.Acquire()
	defer entry.Release()

	payload, err := buildPayload(r, route, pathParams)
	if err != nil {
		middleware.WriteError(w, http.StatusBadRequest, err.Error())
		return
	}

	ctx := r.Context()
	if timeout := time.Duration(route.TimeoutMs) * time.Millisecond; timeout > 0 {
		var cancel context.CancelFunc
		ctx, cancel = context.WithTimeout(ctx, timeout)
		defer cancel()
	}

	userID := middleware.UserIDFromContext(ctx)
	if userID != "" {
		ctx = metadata.NewOutgoingContext(ctx, metadata.Pairs("x-user-id", userID))
	}

	resp, err := entry.Invoker.Invoke(ctx, route.Target, payload)
	if err != nil {
		code, body := mapError(err)
		w.WriteHeader(code)
		w.Write(body)
		return
	}

	w.WriteHeader(http.StatusOK)
	w.Write(resp)
}

func buildPayload(r *http.Request, route *config.RouteConfig, pathParams map[string]string) ([]byte, error) {
	var body map[string]interface{}

	if r.Body != nil {
		if err := json.NewDecoder(r.Body).Decode(&body); err != nil && err != io.EOF {
			return nil, err
		}
		r.Body.Close()
	}

	if body == nil {
		body = make(map[string]interface{})
	}

	for paramName, fieldName := range route.PathParams {
		if val, ok := pathParams[paramName]; ok {
			body[fieldName] = val
		}
	}

	return json.Marshal(body)
}

func mapError(err error) (int, []byte) {
	var invErr *transport.InvokeError
	if !asInvokeError(err, &invErr) {
		resp, _ := json.Marshal(map[string]string{"error": "internal error"})
		return http.StatusInternalServerError, resp
	}

	msg := invErr.Message

	var httpStatus int
	switch invErr.Code {
	case codes.OK:
		httpStatus = http.StatusOK
	case codes.InvalidArgument:
		httpStatus = http.StatusBadRequest
	case codes.Unauthenticated:
		httpStatus = http.StatusUnauthorized
	case codes.PermissionDenied:
		httpStatus = http.StatusForbidden
	case codes.NotFound:
		httpStatus = http.StatusNotFound
	case codes.AlreadyExists:
		httpStatus = http.StatusConflict
	case codes.ResourceExhausted:
		httpStatus = http.StatusTooManyRequests
	case codes.Unavailable:
		httpStatus = http.StatusServiceUnavailable
	case codes.DeadlineExceeded:
		httpStatus = http.StatusGatewayTimeout
	default:
		httpStatus = http.StatusInternalServerError
	}

	resp, _ := json.Marshal(map[string]string{"error": msg})
	return httpStatus, resp
}

func asInvokeError(err error, target **transport.InvokeError) bool {
	if err == nil {
		return false
	}
	ie, ok := err.(*transport.InvokeError)
	if ok {
		*target = ie
		return true
	}
	return false
}
