package transport

import (
	"context"
	"fmt"
	"io"
	"strings"
	"sync"
	"time"

	"github.com/jhump/protoreflect/desc"
	"github.com/jhump/protoreflect/dynamic"
	"github.com/jhump/protoreflect/grpcreflect"
	"google.golang.org/grpc"
	"google.golang.org/grpc/codes"
	"google.golang.org/grpc/credentials/insecure"
	grpcstatus "google.golang.org/grpc/status"
)

type GRPCReflectInvoker struct {
	conn   *grpc.ClientConn
	client *grpcreflect.Client

	mu    sync.RWMutex
	cache map[string]*desc.MethodDescriptor
}

func NewGRPCReflectInvoker(address string) (*GRPCReflectInvoker, error) {
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	conn, err := grpc.DialContext(ctx, address,
		grpc.WithTransportCredentials(insecure.NewCredentials()),
		grpc.WithBlock(),
	)
	if err != nil {
		return nil, fmt.Errorf("dial %s: %w", address, err)
	}

	client := grpcreflect.NewClientAuto(context.Background(), conn)

	return &GRPCReflectInvoker{
		conn:   conn,
		client: client,
		cache:  make(map[string]*desc.MethodDescriptor),
	}, nil
}

func (i *GRPCReflectInvoker) Close() error {
	i.client.Reset()
	return i.conn.Close()
}

func (i *GRPCReflectInvoker) resolveMethod(target string) (*desc.MethodDescriptor, error) {
	i.mu.RLock()
	md, ok := i.cache[target]
	i.mu.RUnlock()
	if ok {
		return md, nil
	}

	parts := strings.SplitN(target, "/", 2)
	if len(parts) != 2 {
		return nil, fmt.Errorf("invalid target %q: expected package.ServiceName/MethodName", target)
	}
	serviceName := parts[0]
	methodName := parts[1]

	svc, err := i.client.ResolveService(serviceName)
	if err != nil {
		return nil, fmt.Errorf("resolve service %q: %w", serviceName, err)
	}

	md = svc.FindMethodByName(methodName)
	if md == nil {
		return nil, fmt.Errorf("method %q not found in service %q", methodName, serviceName)
	}

	i.mu.Lock()
	i.cache[target] = md
	i.mu.Unlock()

	return md, nil
}

func (i *GRPCReflectInvoker) ClearCache() {
	i.mu.Lock()
	i.cache = make(map[string]*desc.MethodDescriptor)
	i.mu.Unlock()
}

func (i *GRPCReflectInvoker) Invoke(ctx context.Context, target string, payload []byte) ([]byte, error) {
	md, err := i.resolveMethod(target)
	if err != nil {
		return nil, &InvokeError{Code: codes.Internal, Message: err.Error()}
	}

	inMsg := dynamic.NewMessage(md.GetInputType())
	if err := inMsg.UnmarshalJSON(payload); err != nil {
		return nil, &InvokeError{Code: codes.InvalidArgument, Message: fmt.Sprintf("invalid payload: %v", err)}
	}

	outMsg := dynamic.NewMessage(md.GetOutputType())

	fullMethod := "/" + target
	if err := i.conn.Invoke(ctx, fullMethod, inMsg, outMsg); err != nil {
		st, ok := grpcstatus.FromError(err)
		if ok {
			return nil, &InvokeError{Code: st.Code(), Message: st.Message()}
		}
		return nil, &InvokeError{Code: codes.Internal, Message: err.Error()}
	}

	return outMsg.MarshalJSON()
}

var _ Invoker = (*GRPCReflectInvoker)(nil)
var _ io.Closer = (*GRPCReflectInvoker)(nil)
