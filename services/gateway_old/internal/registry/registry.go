package registry

import (
	"context"
	"fmt"
	"io"
	"sync"
	"sync/atomic"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/transport"
)

type ServiceEntry struct {
	Config  config.ServiceConfig
	Invoker transport.Invoker
	Routes  []config.RouteConfig
	wg      sync.WaitGroup
}

func (e *ServiceEntry) Acquire() {
	e.wg.Add(1)
}

func (e *ServiceEntry) Release() {
	e.wg.Done()
}

type lazyGRPCReflectInvoker struct {
	address string
	mu      sync.Mutex
	invoker transport.Invoker
}

func (l *lazyGRPCReflectInvoker) Invoke(ctx context.Context, target string, payload []byte) ([]byte, error) {
	inv, err := l.getOrCreate()
	if err != nil {
		return nil, err
	}
	return inv.Invoke(ctx, target, payload)
}

func (l *lazyGRPCReflectInvoker) getOrCreate() (transport.Invoker, error) {
	l.mu.Lock()
	defer l.mu.Unlock()
	if l.invoker != nil {
		return l.invoker, nil
	}
	inv, err := transport.NewGRPCReflectInvoker(l.address)
	if err != nil {
		return nil, err
	}
	l.invoker = inv
	return inv, nil
}

func (l *lazyGRPCReflectInvoker) Close() error {
	l.mu.Lock()
	defer l.mu.Unlock()
	if c, ok := l.invoker.(io.Closer); ok {
		return c.Close()
	}
	return nil
}

type registryState struct {
	entries []*ServiceEntry
	byName  map[string]*ServiceEntry
}

type Registry struct {
	state atomic.Pointer[registryState]
}

func New() *Registry {
	return &Registry{}
}

func (r *Registry) LoadFrom(cfg *config.GatewayConfig) error {
	entries := make([]*ServiceEntry, 0, len(cfg.Services))
	byName := make(map[string]*ServiceEntry, len(cfg.Services))

	for i := range cfg.Services {
		svc := cfg.Services[i]
		routes := make([]config.RouteConfig, len(svc.Routes))
		copy(routes, svc.Routes)

		var invoker transport.Invoker
		switch svc.Transport {
		case "grpc_reflect":
			invoker = &lazyGRPCReflectInvoker{address: svc.Address}
		case "rest":
			invoker = &transport.RESTInvoker{}
		case "broker":
			invoker = &transport.BrokerInvoker{}
		default:
			return fmt.Errorf("service %q: unsupported transport %q", svc.Name, svc.Transport)
		}

		entry := &ServiceEntry{
			Config:  svc,
			Invoker: invoker,
			Routes:  routes,
		}
		entries = append(entries, entry)
		byName[svc.Name] = entry
	}

	oldState := r.state.Swap(&registryState{
		entries: entries,
		byName:  byName,
	})

	if oldState != nil {
		go func() {
			for _, entry := range oldState.entries {
				entry.wg.Wait()
				if c, ok := entry.Invoker.(io.Closer); ok {
					c.Close()
				}
			}
		}()
	}

	return nil
}

func (r *Registry) EntryFor(name string) *ServiceEntry {
	s := r.state.Load()
	if s == nil {
		return nil
	}
	return s.byName[name]
}

func (r *Registry) Services() []*ServiceEntry {
	s := r.state.Load()
	if s == nil {
		return nil
	}
	result := make([]*ServiceEntry, len(s.entries))
	copy(result, s.entries)
	return result
}

func (r *Registry) Drain() {
	s := r.state.Load()
	if s == nil {
		return
	}
	for _, entry := range s.entries {
		entry.wg.Wait()
	}
}
