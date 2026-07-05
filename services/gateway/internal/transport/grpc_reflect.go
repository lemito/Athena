package transport

import "context"

type GRPCReflectInvoker struct{}

func NewGRPCReflectInvoker(address string) (*GRPCReflectInvoker, error) {
	return &GRPCReflectInvoker{}, nil
}

func (i *GRPCReflectInvoker) Invoke(ctx context.Context, target string, payload []byte) ([]byte, error) {
	return nil, nil
}
