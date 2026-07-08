package main

import (
	"context"
	"fmt"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"strconv"
	"syscall"
	"time"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/middleware"
	"athena/services/gateway/internal/proxy"
	"athena/services/gateway/internal/registry"
	"athena/services/gateway/internal/router"
	"athena/services/gateway/internal/watcher"
	"go.uber.org/zap"
)

func main() {
	logger, err := zap.NewProduction()
	if err != nil {
		panic(err)
	}
	defer logger.Sync()
	sugar := logger.Sugar()

	configPath := "configs/config.yaml"
	if p := os.Getenv("GATEWAY_CONFIG"); p != "" {
		configPath = p
	}

	cfg, err := config.Load(configPath)
	if err != nil {
		sugar.Fatalw("failed to load config", "path", configPath, "error", err)
	}

	absPath, err := filepath.Abs(configPath)
	if err != nil {
		sugar.Fatalw("failed to resolve config path", "error", err)
	}
	sugar.Infow("config loaded", "path", absPath, "services", len(cfg.Services))

	reg := registry.New()
	if err := reg.LoadFrom(cfg); err != nil {
		sugar.Fatalw("failed to load registry", "error", err)
	}
	sugar.Infow("registry initialized", "routes", countRoutes(reg.Services()))

	proxyHandler := proxy.New(reg, logger)
	jwtHandler := middleware.NewJWTAuthMiddleware(proxyHandler, &cfg.Auth, logger)
	rtr := router.New(jwtHandler)
	rtr.Rebuild(reg.Services())

	w := watcher.New(cfg, reg, rtr, logger)
	w.SetConfigPath(absPath)
	rtr.SetAdminHandler(w.AdminHandler())

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	if err := w.Start(ctx); err != nil {
		sugar.Fatalw("failed to start watcher", "error", err)
	}

	handler := middleware.NewLoggerMiddleware(rtr, logger)

	port := cfg.Server.Port
	if p := os.Getenv("GATEWAY_PORT"); p != "" {
		if v, err := strconv.Atoi(p); err == nil && v > 0 {
			port = v
		}
	}
	if port <= 0 {
		port = 8080
	}

	srv := &http.Server{
		Addr:    fmt.Sprintf(":%d", port),
		Handler: handler,
	}

	ctx2, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()

	go func() {
		sugar.Infow("gateway listening", "port", port)
		if err := srv.ListenAndServe(); err != nil && err != http.ErrServerClosed {
			sugar.Fatalw("server error", "error", err)
		}
	}()

	<-ctx2.Done()
	sugar.Info("shutting down gracefully...")

	shutdownCtx, shutdownCancel := context.WithTimeout(context.Background(), 30*time.Second)
	defer shutdownCancel()

	if err := srv.Shutdown(shutdownCtx); err != nil {
		sugar.Fatalw("forced shutdown", "error", err)
	}

	reg.Drain()

	sugar.Info("server stopped")
}

func countRoutes(entries []*registry.ServiceEntry) int {
	n := 0
	for _, e := range entries {
		n += len(e.Routes)
	}
	return n
}
