package middleware

import (
	"crypto/x509"
	"encoding/pem"
	"errors"
	"fmt"
	"net/http"
	"os"
	"strings"

	"athena/services/gateway/internal/config"
	"github.com/golang-jwt/jwt/v5"
	"go.uber.org/zap"
)

func NewJWTAuthMiddleware(next http.Handler, cfg *config.AuthConfig, logger *zap.Logger) http.Handler {
	secret := os.Getenv(cfg.JWTSecretEnv)

	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		route := RouteFromContext(r.Context())
		if route == nil || !route.AuthRequired {
			next.ServeHTTP(w, r)
			return
		}

		authHeader := r.Header.Get("Authorization")
		if authHeader == "" || !strings.HasPrefix(authHeader, "Bearer ") {
			WriteError(w, http.StatusUnauthorized, "unauthorized")
			return
		}

		tokenStr := strings.TrimPrefix(authHeader, "Bearer ")
		token, err := jwt.Parse(tokenStr, func(token *jwt.Token) (interface{}, error) {
			if token.Method.Alg() != cfg.JWTAlgorithm {
				return nil, fmt.Errorf("unexpected signing method: %v", token.Header["alg"])
			}
			switch cfg.JWTAlgorithm {
			case "HS256", "HS384", "HS512":
				return []byte(secret), nil
			case "RS256", "RS384", "RS512":
				block, _ := pem.Decode([]byte(secret))
				if block == nil {
					return nil, errors.New("failed to decode PEM block")
				}
				return x509.ParsePKIXPublicKey(block.Bytes)
			case "ES256", "ES384", "ES512":
				block, _ := pem.Decode([]byte(secret))
				if block == nil {
					return nil, errors.New("failed to decode PEM block")
				}
				key, err := x509.ParsePKIXPublicKey(block.Bytes)
				if err != nil {
					return nil, err
				}
				return key, nil
			default:
				return nil, fmt.Errorf("unsupported algorithm: %s", cfg.JWTAlgorithm)
			}
		})
		if err != nil || !token.Valid {
			logger.Warn("jwt validation failed", zap.Error(err))
			WriteError(w, http.StatusUnauthorized, "unauthorized")
			return
		}

		claims, ok := token.Claims.(jwt.MapClaims)
		if !ok {
			WriteError(w, http.StatusUnauthorized, "unauthorized")
			return
		}

		userID, _ := claims["user_id"].(string)
		ctx := WithUserID(r.Context(), userID)
		next.ServeHTTP(w, r.WithContext(ctx))
	})
}
