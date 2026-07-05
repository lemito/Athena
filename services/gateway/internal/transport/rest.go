package transport

import (
	"context"
	"errors"
)

var ErrNotImplemented = errors.New("REST transport not implemented")

type RESTInvoker struct{}

func (i *RESTInvoker) Invoke(ctx context.Context, target string, payload []byte) ([]byte, error) {
	return nil, ErrNotImplemented
}
