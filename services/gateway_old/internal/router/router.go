package router

import (
	"encoding/json"
	"net/http"
	"sync/atomic"

	"athena/services/gateway/internal/middleware"
	"athena/services/gateway/internal/registry"
)

type Router struct {
	mux          atomic.Pointer[http.ServeMux]
	next         http.Handler
	adminHandler http.Handler
}

func New(next http.Handler) *Router {
	return &Router{next: next}
}

func (r *Router) SetAdminHandler(h http.Handler) {
	r.adminHandler = h
}

func (r *Router) Rebuild(entries []*registry.ServiceEntry) {
	mux := http.NewServeMux()

	for _, svc := range entries {
		for _, rt := range svc.Routes {
			route := rt
			pattern := route.Method + " " + route.Path
			mux.HandleFunc(pattern, func(w http.ResponseWriter, req *http.Request) {
				params := make(map[string]string)
				for name := range route.PathParams {
					params[name] = req.PathValue(name)
				}

				ctx := middleware.WithRoute(req.Context(), &route)
				ctx = middleware.WithPathParams(ctx, params)
				req = req.WithContext(ctx)

				if r.next != nil {
					r.next.ServeHTTP(w, req)
					return
				}

				w.Header().Set("Content-Type", "application/json")
				w.WriteHeader(http.StatusOK)
				json.NewEncoder(w).Encode(map[string]interface{}{
					"route":       route.Target,
					"path_params": params,
				})
			})
		}
	}

	r.mux.Store(mux)
}

func (r *Router) ServeHTTP(w http.ResponseWriter, req *http.Request) {
	if req.URL.Path == "/health" {
		w.Header().Set("Content-Type", "application/json")
		w.WriteHeader(http.StatusOK)
		json.NewEncoder(w).Encode(map[string]string{"status": "ok"})
		return
	}

	if req.URL.Path == "/admin/reload" {
		if r.adminHandler != nil {
			r.adminHandler.ServeHTTP(w, req)
		} else {
			middleware.WriteError(w, http.StatusNotFound, "not found")
		}
		return
	}

	mux := r.mux.Load()
	if mux == nil {
		middleware.WriteError(w, http.StatusNotFound, "not found")
		return
	}
	mux.ServeHTTP(w, req)
}
