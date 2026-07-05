package transport

import "context"

type Invoker interface {
	Invoke(ctx context.Context, target string, payload []byte) ([]byte, error)
}
