package transport

import (
	"context"
	"errors"
)

var ErrBrokerNotImplemented = errors.New("broker transport not implemented")

type BrokerInvoker struct{}

func (i *BrokerInvoker) Invoke(ctx context.Context, target string, payload []byte) ([]byte, error) {
	return nil, ErrBrokerNotImplemented
}
