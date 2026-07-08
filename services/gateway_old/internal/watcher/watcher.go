package watcher

import (
	"context"
	"encoding/json"
	"net/http"
	"os"
	"path/filepath"
	"time"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/middleware"
	"athena/services/gateway/internal/registry"
	"athena/services/gateway/internal/router"
	"github.com/fsnotify/fsnotify"
	"go.uber.org/zap"
)

type Watcher struct {
	configPath string
	registry   *registry.Registry
	router     *router.Router
	logger     *zap.Logger
	cfg        *config.GatewayConfig
}

func New(cfg *config.GatewayConfig, reg *registry.Registry, rtr *router.Router, logger *zap.Logger) *Watcher {
	return &Watcher{
		configPath: "",
		registry:   reg,
		router:     rtr,
		logger:     logger,
		cfg:        cfg,
	}
}

func (w *Watcher) SetConfigPath(path string) {
	w.configPath = path
}

func (w *Watcher) Start(ctx context.Context) error {
	if w.configPath == "" {
		return nil
	}

	watcher, err := fsnotify.NewWatcher()
	if err != nil {
		return err
	}

	dir := filepath.Dir(w.configPath)
	if err := watcher.Add(dir); err != nil {
		watcher.Close()
		return err
	}

	var debounce *time.Timer

	go func() {
		defer watcher.Close()

		for {
			select {
			case event := <-watcher.Events:
				if event.Name == w.configPath {
					if debounce != nil {
						debounce.Stop()
					}
					debounce = time.AfterFunc(500*time.Millisecond, func() {
						w.reload()
					})
				}
			case err := <-watcher.Errors:
				w.logger.Warn("watcher error", zap.Error(err))
			case <-ctx.Done():
				if debounce != nil {
					debounce.Stop()
				}
				return
			}
		}
	}()

	return nil
}

func (w *Watcher) reload() {
	w.logger.Info("config file changed, reloading...")

	newCfg, err := config.Load(w.configPath)
	if err != nil {
		w.logger.Warn("config reload failed", zap.Error(err))
		return
	}

	diffServices(w.cfg, newCfg, w.logger)

	if err := w.registry.LoadFrom(newCfg); err != nil {
		w.logger.Warn("registry reload failed", zap.Error(err))
		return
	}

	w.router.Rebuild(w.registry.Services())
	w.cfg = newCfg

	w.logger.Info("config reloaded successfully")
}

func (w *Watcher) AdminHandler() http.Handler {
	return http.HandlerFunc(func(rw http.ResponseWriter, r *http.Request) {
		if r.Method != "POST" {
			middleware.WriteError(rw, http.StatusMethodNotAllowed, "method not allowed")
			return
		}

		token := r.Header.Get("X-Admin-Token")
		expected := os.Getenv(w.cfg.Server.AdminTokenEnv)
		if token != expected {
			middleware.WriteError(rw, http.StatusUnauthorized, "unauthorized")
			return
		}

		w.logger.Info("admin reload triggered")

		newCfg, err := config.Load(w.configPath)
		if err != nil {
			w.logger.Warn("admin reload: config load failed", zap.Error(err))
			middleware.WriteError(rw, http.StatusBadRequest, err.Error())
			return
		}

		diffServices(w.cfg, newCfg, w.logger)

		if err := w.registry.LoadFrom(newCfg); err != nil {
			w.logger.Warn("admin reload: registry load failed", zap.Error(err))
			middleware.WriteError(rw, http.StatusBadRequest, err.Error())
			return
		}

		w.router.Rebuild(w.registry.Services())
		w.cfg = newCfg

		rw.Header().Set("Content-Type", "application/json")
		rw.WriteHeader(http.StatusOK)
		json.NewEncoder(rw).Encode(map[string]string{"status": "ok"})
	})
}

func diffServices(old, new *config.GatewayConfig, logger *zap.Logger) {
	oldMap := make(map[string]bool)
	for _, s := range old.Services {
		oldMap[s.Name] = true
	}

	for _, s := range new.Services {
		if !oldMap[s.Name] {
			logger.Info("service added", zap.String("name", s.Name), zap.Int("routes", len(s.Routes)))
		} else {
			logger.Info("service updated", zap.String("name", s.Name), zap.Int("routes", len(s.Routes)))
		}
	}

	newMap := make(map[string]bool)
	for _, s := range new.Services {
		newMap[s.Name] = true
	}
	for _, s := range old.Services {
		if !newMap[s.Name] {
			logger.Info("service removed", zap.String("name", s.Name))
		}
	}
}
