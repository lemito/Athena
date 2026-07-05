package registry

import (
	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/transport"
	"sync"
)

type ServiceEntry struct {
	Invoker transport.Invoker
	Routes  []config.RouteConfig
	stopped chan struct{}
}

type Registry struct {
	mu       sync.RWMutex
	entries  map[string]*ServiceEntry
	services map[string]*ServiceEntry
}

func New() *Registry {
	return &Registry{
		entries:  make(map[string]*ServiceEntry),
		services: make(map[string]*ServiceEntry),
	}
}

func (r *Registry) LoadFrom(cfg *config.GatewayConfig) error {
	return nil
}
