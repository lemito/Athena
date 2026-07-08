package registry

import (
	"context"
	"sync"
	"testing"
	"time"

	"athena/services/gateway/internal/config"
	"athena/services/gateway/internal/transport"
)

func TestLoadFrom_CreatesEntries(t *testing.T) {
	r := New()
	cfg := &config.GatewayConfig{
		Services: []config.ServiceConfig{
			{
				Name:             "svc1",
				Transport:        "rest",
				Address:          "addr:1",
				DefaultTimeoutMs: 1000,
				Routes: []config.RouteConfig{
					{Path: "/a", Method: "GET", Target: "svc1/A"},
				},
			},
			{
				Name:             "svc2",
				Transport:        "broker",
				Address:          "addr:2",
				DefaultTimeoutMs: 2000,
				Routes: []config.RouteConfig{
					{Path: "/b", Method: "POST", Target: "svc2/B"},
				},
			},
			{
				Name:             "svc3",
				Transport:        "grpc_reflect",
				Address:          "addr:3",
				DefaultTimeoutMs: 3000,
				Routes: []config.RouteConfig{
					{Path: "/c", Method: "PUT", Target: "svc3/C"},
				},
			},
		},
	}

	if err := r.LoadFrom(cfg); err != nil {
		t.Fatalf("LoadFrom: %v", err)
	}

	entries := r.Services()
	if len(entries) != 3 {
		t.Fatalf("expected 3 entries, got %d", len(entries))
	}

	if entry := r.EntryFor("svc1"); entry == nil {
		t.Fatal("expected entry for svc1")
	} else if _, ok := entry.Invoker.(*transport.RESTInvoker); !ok {
		t.Fatal("expected RESTInvoker for rest transport")
	}

	if entry := r.EntryFor("svc2"); entry == nil {
		t.Fatal("expected entry for svc2")
	} else if _, ok := entry.Invoker.(*transport.BrokerInvoker); !ok {
		t.Fatal("expected BrokerInvoker for broker transport")
	}

	if entry := r.EntryFor("svc3"); entry == nil {
		t.Fatal("expected entry for svc3")
	} else if entry.Invoker == nil {
		t.Fatal("expected lazy invoker for grpc_reflect")
	}

	if entry := r.EntryFor("nonexistent"); entry != nil {
		t.Fatal("expected nil for nonexistent service")
	}
}

func TestLoadFrom_InvalidTransport(t *testing.T) {
	r := New()
	cfg := &config.GatewayConfig{
		Services: []config.ServiceConfig{
			{
				Name:      "bad",
				Transport: "invalid",
				Address:   "addr:1",
			},
		},
	}

	err := r.LoadFrom(cfg)
	if err == nil {
		t.Fatal("expected error for invalid transport")
	}
}

type mockCloser struct {
	transport.Invoker
	closed bool
	mu     sync.Mutex
}

func (m *mockCloser) Close() error {
	m.mu.Lock()
	m.closed = true
	m.mu.Unlock()
	return nil
}

func (m *mockCloser) Invoke(ctx context.Context, target string, payload []byte) ([]byte, error) {
	return nil, nil
}

func TestRegistry_Drain(t *testing.T) {
	r := New()
	cfg := &config.GatewayConfig{
		Services: []config.ServiceConfig{
			{
				Name:             "svc",
				Transport:        "rest",
				Address:          "addr:1",
				DefaultTimeoutMs: 1000,
				Routes: []config.RouteConfig{
					{Path: "/a", Method: "GET", Target: "svc/A"},
				},
			},
		},
	}

	if err := r.LoadFrom(cfg); err != nil {
		t.Fatalf("LoadFrom: %v", err)
	}

	mock := &mockCloser{}
	entry := r.EntryFor("svc")
	entry.Invoker = mock

	entry.Acquire()

	done := make(chan struct{})
	go func() {
		r.Drain()
		close(done)
	}()

	select {
	case <-done:
		t.Fatal("Drain should block while entry is acquired")
	case <-time.After(50 * time.Millisecond):
	}

	entry.Release()

	select {
	case <-done:
	case <-time.After(time.Second):
		t.Fatal("Drain should complete after release")
	}
}

func TestRegistry_AcquireRelease(t *testing.T) {
	r := New()
	cfg := &config.GatewayConfig{
		Services: []config.ServiceConfig{
			{
				Name:             "svc",
				Transport:        "rest",
				Address:          "addr:1",
				DefaultTimeoutMs: 1000,
				Routes: []config.RouteConfig{
					{Path: "/a", Method: "GET", Target: "svc/A"},
				},
			},
		},
	}

	if err := r.LoadFrom(cfg); err != nil {
		t.Fatalf("LoadFrom: %v", err)
	}

	done := make(chan struct{})
	go func() {
		r.Drain()
		close(done)
	}()

	select {
	case <-done:
	case <-time.After(100 * time.Millisecond):
		t.Fatal("Drain should complete immediately with no active requests")
	}
}

func TestRegistry_ConcurrentAccess(t *testing.T) {
	r := New()
	cfg := &config.GatewayConfig{
		Services: []config.ServiceConfig{
			{
				Name:             "svc",
				Transport:        "rest",
				Address:          "addr:1",
				DefaultTimeoutMs: 1000,
				Routes: []config.RouteConfig{
					{Path: "/a", Method: "GET", Target: "svc/A"},
				},
			},
		},
	}

	if err := r.LoadFrom(cfg); err != nil {
		t.Fatalf("LoadFrom: %v", err)
	}

	var wg sync.WaitGroup
	for i := 0; i < 20; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			for j := 0; j < 100; j++ {
				e := r.EntryFor("svc")
				if e == nil {
					t.Error("expected entry")
					return
				}
				r.Services()
			}
		}()
	}
	wg.Wait()
}

func TestRegistry_EmptyConfig(t *testing.T) {
	r := New()
	cfg := &config.GatewayConfig{}

	if err := r.LoadFrom(cfg); err != nil {
		t.Fatalf("LoadFrom: %v", err)
	}

	entries := r.Services()
	if len(entries) != 0 {
		t.Fatalf("expected 0 entries, got %d", len(entries))
	}
}

func TestRegistry_ErrorTransport(t *testing.T) {
	r := New()
	cfg := &config.GatewayConfig{
		Services: []config.ServiceConfig{
			{
				Name:      "svc",
				Transport: "grpc_reflect",
				Address:   "localhost:9999",
				Routes:    []config.RouteConfig{{Path: "/x", Method: "GET", Target: "svc/X", TimeoutMs: 1000}},
			},
		},
	}

	err := r.LoadFrom(cfg)
	if err != nil {
		t.Fatalf("LoadFrom should not fail for grpc_reflect even without connection: %v", err)
	}
}
