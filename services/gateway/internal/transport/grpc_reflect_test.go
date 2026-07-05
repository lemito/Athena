package transport

import (
	"context"
	"errors"
	"net"
	"sync"
	"testing"
	"time"

	"github.com/jhump/protoreflect/desc"
	"github.com/jhump/protoreflect/desc/protoparse"
	"github.com/jhump/protoreflect/dynamic"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/reflection"
	grpcstatus "google.golang.org/grpc/status"
	"google.golang.org/protobuf/reflect/protodesc"
	"google.golang.org/protobuf/reflect/protoregistry"
)

var globalFD *desc.FileDescriptor

func init() {
	parser := protoparse.Parser{
		Accessor: protoparse.FileContentsFromMap(map[string]string{
			"transport_test.proto": `
				syntax = "proto3";
				package transport;

				message PingRequest {
					string message = 1;
				}

				message PingResponse {
					string message = 1;
				}

				service Test {
					rpc UnaryPing(PingRequest) returns (PingResponse);
					rpc UnaryError(PingRequest) returns (PingResponse);
				}
			`,
		}),
	}

	fds, err := parser.ParseFiles("transport_test.proto")
	if err != nil {
		panic(err)
	}
	globalFD = fds[0]

	fdp := globalFD.AsFileDescriptorProto()
	f, err := protodesc.NewFile(fdp, protoregistry.GlobalFiles)
	if err != nil {
		panic(err)
	}
	if err := protoregistry.GlobalFiles.RegisterFile(f); err != nil {
		panic(err)
	}
}

func startReflectServer(t *testing.T) (net.Addr, func()) {
	t.Helper()

	lis, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("listen: %v", err)
	}

	method := globalFD.FindService("transport.Test").FindMethodByName("UnaryPing")

	s := grpc.NewServer()
	s.RegisterService(&grpc.ServiceDesc{
		ServiceName: "transport.Test",
		Methods: []grpc.MethodDesc{
			{
				MethodName: "UnaryPing",
				Handler: func(srv interface{}, ctx context.Context, dec func(interface{}) error, interceptor grpc.UnaryServerInterceptor) (interface{}, error) {
					req := dynamic.NewMessage(method.GetInputType())
					if err := dec(req); err != nil {
						return nil, err
					}
					msg, _ := req.TryGetFieldByName("message")
					msgStr, _ := msg.(string)
					resp := dynamic.NewMessage(method.GetOutputType())
					resp.SetFieldByName("message", "pong:"+msgStr)
					return resp, nil
				},
			},
			{
				MethodName: "UnaryError",
				Handler: func(srv interface{}, ctx context.Context, dec func(interface{}) error, interceptor grpc.UnaryServerInterceptor) (interface{}, error) {
					return nil, grpcstatus.Error(codes.NotFound, "not found")
				},
			},
		},
		Metadata: globalFD.AsFileDescriptorProto(),
	}, nil)

	reflection.Register(s)

	go s.Serve(lis)

	return lis.Addr(), func() { s.GracefulStop() }
}

func TestGRPCReflectInvoker_Invoke(t *testing.T) {
	addr, stop := startReflectServer(t)
	defer stop()

	invoker, err := NewGRPCReflectInvoker(addr.String())
	if err != nil {
		t.Fatalf("NewGRPCReflectInvoker: %v", err)
	}
	defer invoker.Close()

	resp, err := invoker.Invoke(context.Background(), "transport.Test/UnaryPing", []byte(`{"message":"hello"}`))
	if err != nil {
		t.Fatalf("Invoke: %v", err)
	}

	if string(resp) != `{"message":"pong:hello"}` {
		t.Errorf("unexpected response: %s", string(resp))
	}
}

func TestGRPCReflectInvoker_InvokeError(t *testing.T) {
	addr, stop := startReflectServer(t)
	defer stop()

	invoker, err := NewGRPCReflectInvoker(addr.String())
	if err != nil {
		t.Fatalf("NewGRPCReflectInvoker: %v", err)
	}
	defer invoker.Close()

	_, err = invoker.Invoke(context.Background(), "transport.Test/UnaryError", []byte(`{"message":"test"}`))
	if err == nil {
		t.Fatal("expected error")
	}

	var invErr *InvokeError
	if !errors.As(err, &invErr) {
		t.Fatalf("expected InvokeError, got %T", err)
	}
	if invErr.Code != codes.NotFound {
		t.Errorf("expected NotFound, got %v", invErr.Code)
	}
}

func TestGRPCReflectInvoker_MethodNotFound(t *testing.T) {
	addr, stop := startReflectServer(t)
	defer stop()

	invoker, err := NewGRPCReflectInvoker(addr.String())
	if err != nil {
		t.Fatalf("NewGRPCReflectInvoker: %v", err)
	}
	defer invoker.Close()

	_, err = invoker.Invoke(context.Background(), "transport.Test/NonExistent", nil)
	if err == nil {
		t.Fatal("expected error for non-existent method")
	}
}

func TestGRPCReflectInvoker_InvalidPayload(t *testing.T) {
	addr, stop := startReflectServer(t)
	defer stop()

	invoker, err := NewGRPCReflectInvoker(addr.String())
	if err != nil {
		t.Fatalf("NewGRPCReflectInvoker: %v", err)
	}
	defer invoker.Close()

	_, err = invoker.Invoke(context.Background(), "transport.Test/UnaryPing", []byte(`not-json`))
	if err == nil {
		t.Fatal("expected error for invalid JSON")
	}
}

func TestGRPCReflectInvoker_Cache(t *testing.T) {
	addr, stop := startReflectServer(t)
	defer stop()

	invoker, err := NewGRPCReflectInvoker(addr.String())
	if err != nil {
		t.Fatalf("NewGRPCReflectInvoker: %v", err)
	}
	defer invoker.Close()

	payload := []byte(`{"message":"hello"}`)
	for i := 0; i < 5; i++ {
		_, err := invoker.Invoke(context.Background(), "transport.Test/UnaryPing", payload)
		if err != nil {
			t.Fatalf("invoke %d: %v", i, err)
		}
	}

	invoker.mu.RLock()
	cached := len(invoker.cache)
	invoker.mu.RUnlock()
	if cached != 1 {
		t.Errorf("expected 1 cached descriptor, got %d", cached)
	}
}

func TestGRPCReflectInvoker_ParallelInvoke(t *testing.T) {
	addr, stop := startReflectServer(t)
	defer stop()

	invoker, err := NewGRPCReflectInvoker(addr.String())
	if err != nil {
		t.Fatalf("NewGRPCReflectInvoker: %v", err)
	}
	defer invoker.Close()

	var wg sync.WaitGroup
	for i := 0; i < 10; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			resp, err := invoker.Invoke(context.Background(), "transport.Test/UnaryPing", []byte(`{"message":"test"}`))
			if err != nil {
				t.Errorf("unexpected error: %v", err)
				return
			}
			if string(resp) != `{"message":"pong:test"}` {
				t.Errorf("unexpected response: %s", string(resp))
			}
		}()
	}
	wg.Wait()
}

func TestGRPCReflectInvoker_DialError(t *testing.T) {
	lis, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatalf("listen: %v", err)
	}
	freeAddr := lis.Addr().String()
	lis.Close()

	time.Sleep(100 * time.Millisecond)

	_, err = NewGRPCReflectInvoker(freeAddr)
	if err == nil {
		t.Fatal("expected dial error for closed port")
	}
}

func TestGRPCReflectInvoker_ClearCache(t *testing.T) {
	addr, stop := startReflectServer(t)
	defer stop()

	invoker, err := NewGRPCReflectInvoker(addr.String())
	if err != nil {
		t.Fatalf("NewGRPCReflectInvoker: %v", err)
	}
	defer invoker.Close()

	_, err = invoker.Invoke(context.Background(), "transport.Test/UnaryPing", []byte(`{"message":"hello"}`))
	if err != nil {
		t.Fatalf("first invoke: %v", err)
	}

	invoker.ClearCache()

	invoker.mu.RLock()
	cached := len(invoker.cache)
	invoker.mu.RUnlock()
	if cached != 0 {
		t.Errorf("expected empty cache after clear, got %d", cached)
	}
}
