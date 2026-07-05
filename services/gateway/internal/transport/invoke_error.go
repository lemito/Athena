package transport

import (
	"fmt"

	"google.golang.org/grpc/codes"
)

type InvokeError struct {
	Code    codes.Code
	Message string
}

func (e *InvokeError) Error() string {
	return fmt.Sprintf("rpc error: code = %s desc = %s", e.Code, e.Message)
}

func (e *InvokeError) GRPCStatus() codes.Code {
	return e.Code
}
