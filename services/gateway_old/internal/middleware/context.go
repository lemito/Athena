package middleware

import (
	"context"
	"net/http"

	"athena/services/gateway/internal/config"
)

type ctxKey int

const (
	ctxKeyRoute ctxKey = iota
	ctxKeyPathParams
	ctxKeyUserID
)

func WithRoute(ctx context.Context, route *config.RouteConfig) context.Context {
	return context.WithValue(ctx, ctxKeyRoute, route)
}

func RouteFromContext(ctx context.Context) *config.RouteConfig {
	v, _ := ctx.Value(ctxKeyRoute).(*config.RouteConfig)
	return v
}

func WithPathParams(ctx context.Context, params map[string]string) context.Context {
	return context.WithValue(ctx, ctxKeyPathParams, params)
}

func PathParamsFromContext(ctx context.Context) map[string]string {
	v, _ := ctx.Value(ctxKeyPathParams).(map[string]string)
	return v
}

func WithUserID(ctx context.Context, userID string) context.Context {
	return context.WithValue(ctx, ctxKeyUserID, userID)
}

func UserIDFromContext(ctx context.Context) string {
	v, _ := ctx.Value(ctxKeyUserID).(string)
	return v
}

func RouteAndParamsFromRequest(r *http.Request) (*config.RouteConfig, map[string]string) {
	return RouteFromContext(r.Context()), PathParamsFromContext(r.Context())
}
